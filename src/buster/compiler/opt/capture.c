// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path seam implementation (#5520, #5522 Opt-1):
//   - Opt-1.2: WfOptUnitStore persistent per-unit function capture & O(1) definition-time binding journal.
//   - Opt-1.4: Clang 23.1.4 predefines & Fallback Compatibility Contract (--opt-strict, incompatible-flag refusal).
// Compiled ONLY when BUSTER_WF_OPT == 1. Zero recursion, single return per function, zero extra glibc symbols.
#pragma once

// Whether the driver has the stages after B1 (compiler/opt/codegen.c), and so optimizes functions at all (#5829).
#ifndef BUSTER_WF_OPT_CODEGEN
#define BUSTER_WF_OPT_CODEGEN 0
#endif

#include <cpuid.h>

// ---------------------------------------------------------------------------
// 1. Target ISA Resolution & Clang 23.1.4 Predefine Matrix (Opt-1.4)
// ---------------------------------------------------------------------------

BUSTER_WF_COLD
static uint64_t wf_opt_detect_native_isa_cold(void)
{
    uint64_t mask = BUSTER_WF_ISA_MASK_X86_64;
    unsigned int eax = 0u;
    unsigned int ebx = 0u;
    unsigned int ecx = 0u;
    unsigned int edx = 0u;
    const unsigned int max_leaf = __get_cpuid_max(0u, NULL);
    if (max_leaf >= 1u)
    {
        __cpuid(1u, eax, ebx, ecx, edx);
        if ((ecx & (1u << 0)) != 0u)
        {
            mask |= BUSTER_WF_ISA_SSE3;
        }
        if ((ecx & (1u << 1)) != 0u)
        {
            mask |= BUSTER_WF_ISA_PCLMUL;
        }
        if ((ecx & (1u << 9)) != 0u)
        {
            mask |= BUSTER_WF_ISA_SSSE3;
        }
        if ((ecx & (1u << 12)) != 0u)
        {
            mask |= BUSTER_WF_ISA_FMA;
        }
        if ((ecx & (1u << 13)) != 0u)
        {
            mask |= BUSTER_WF_ISA_CX16;
        }
        if ((ecx & (1u << 19)) != 0u)
        {
            mask |= BUSTER_WF_ISA_SSE4_1;
        }
        if ((ecx & (1u << 20)) != 0u)
        {
            mask |= BUSTER_WF_ISA_SSE4_2 | BUSTER_WF_ISA_CRC32;
        }
        if ((ecx & (1u << 22)) != 0u)
        {
            mask |= BUSTER_WF_ISA_MOVBE;
        }
        if ((ecx & (1u << 23)) != 0u)
        {
            mask |= BUSTER_WF_ISA_POPCNT;
        }
        if ((ecx & (1u << 25)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AES;
        }
        if ((ecx & (1u << 26)) != 0u)
        {
            mask |= BUSTER_WF_ISA_XSAVE;
        }
        if ((ecx & (1u << 28)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX;
        }
        if ((ecx & (1u << 29)) != 0u)
        {
            mask |= BUSTER_WF_ISA_F16C;
        }
        if ((ecx & (1u << 30)) != 0u)
        {
            mask |= BUSTER_WF_ISA_RDRND;
        }
    }
    if (max_leaf >= 7u)
    {
        __cpuid_count(7u, 0u, eax, ebx, ecx, edx);
        if ((ebx & (1u << 0)) != 0u)
        {
            mask |= BUSTER_WF_ISA_FSGSBASE;
        }
        if ((ebx & (1u << 3)) != 0u)
        {
            mask |= BUSTER_WF_ISA_BMI;
        }
        if ((ebx & (1u << 5)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX2;
        }
        if ((ebx & (1u << 8)) != 0u)
        {
            mask |= BUSTER_WF_ISA_BMI2;
        }
        if ((ebx & (1u << 10)) != 0u)
        {
            mask |= BUSTER_WF_ISA_INVPCID;
        }
        if ((ebx & (1u << 16)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX512F;
        }
        if ((ebx & (1u << 17)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX512DQ;
        }
        if ((ebx & (1u << 18)) != 0u)
        {
            mask |= BUSTER_WF_ISA_RDSEED;
        }
        if ((ebx & (1u << 19)) != 0u)
        {
            mask |= BUSTER_WF_ISA_ADX;
        }
        if ((ebx & (1u << 21)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX512IFMA;
        }
        if ((ebx & (1u << 23)) != 0u)
        {
            mask |= BUSTER_WF_ISA_CLFLUSHOPT;
        }
        if ((ebx & (1u << 24)) != 0u)
        {
            mask |= BUSTER_WF_ISA_CLWB;
        }
        if ((ebx & (1u << 28)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX512CD;
        }
        if ((ebx & (1u << 29)) != 0u)
        {
            mask |= BUSTER_WF_ISA_SHA;
        }
        if ((ebx & (1u << 30)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX512BW;
        }
        if ((ebx & (1u << 31)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX512VL;
        }
        if ((ecx & (1u << 1)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX512VBMI;
        }
        if ((ecx & (1u << 3)) != 0u)
        {
            mask |= BUSTER_WF_ISA_PKU;
        }
        if ((ecx & (1u << 6)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX512VBMI2;
        }
        if ((ecx & (1u << 7)) != 0u)
        {
            mask |= BUSTER_WF_ISA_SHSTK;
        }
        if ((ecx & (1u << 8)) != 0u)
        {
            mask |= BUSTER_WF_ISA_GFNI;
        }
        if ((ecx & (1u << 9)) != 0u)
        {
            mask |= BUSTER_WF_ISA_VAES;
        }
        if ((ecx & (1u << 10)) != 0u)
        {
            mask |= BUSTER_WF_ISA_VPCLMULQDQ;
        }
        if ((ecx & (1u << 11)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX512VNNI;
        }
        if ((ecx & (1u << 12)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX512BITALG;
        }
        if ((ecx & (1u << 14)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX512VPOPCNTDQ;
        }
        if ((ecx & (1u << 22)) != 0u)
        {
            mask |= BUSTER_WF_ISA_RDPID;
        }
        if ((ecx & (1u << 27)) != 0u)
        {
            mask |= BUSTER_WF_ISA_MOVDIRI;
        }
        if ((ecx & (1u << 28)) != 0u)
        {
            mask |= BUSTER_WF_ISA_MOVDIR64B;
        }
        if ((edx & (1u << 8)) != 0u)
        {
            mask |= BUSTER_WF_ISA_AVX512VP2INTERSECT;
        }
        if (eax >= 1u)
        {
            unsigned int a1 = 0u;
            unsigned int b1 = 0u;
            unsigned int c1 = 0u;
            unsigned int d1 = 0u;
            __cpuid_count(7u, 1u, a1, b1, c1, d1);
            if ((a1 & (1u << 4)) != 0u)
            {
                mask |= BUSTER_WF_ISA_AVXVNNI;
            }
            if ((a1 & (1u << 5)) != 0u)
            {
                mask |= BUSTER_WF_ISA_AVX512BF16;
            }
        }
    }
    const unsigned int max_ext = __get_cpuid_max(0x80000000u, NULL);
    if (max_ext >= 0x80000001u)
    {
        __cpuid(0x80000001u, eax, ebx, ecx, edx);
        if ((ecx & (1u << 0)) != 0u)
        {
            mask |= BUSTER_WF_ISA_LAHF_SAHF;
        }
        if ((ecx & (1u << 5)) != 0u)
        {
            mask |= BUSTER_WF_ISA_LZCNT;
        }
        if ((ecx & (1u << 6)) != 0u)
        {
            mask |= BUSTER_WF_ISA_SSE4A;
        }
        if ((ecx & (1u << 8)) != 0u)
        {
            mask |= BUSTER_WF_ISA_PRFCHW;
        }
    }
    return mask;
}

BUSTER_WF_COLD
static uint64_t wf_opt_resolve_isa_mask_cold(const WfOptCfg* cfg)
{
    uint64_t m = BUSTER_WF_ISA_MASK_X86_64;
    switch (cfg->arch)
    {
        case WF_OPT_ARCH_X86_64:
            m = BUSTER_WF_ISA_MASK_X86_64;
            break;
        case WF_OPT_ARCH_V2:
            m = BUSTER_WF_ISA_MASK_V2;
            break;
        case WF_OPT_ARCH_V3:
            m = BUSTER_WF_ISA_MASK_V3;
            break;
        case WF_OPT_ARCH_V4:
            m = BUSTER_WF_ISA_MASK_V4;
            break;
        case WF_OPT_ARCH_ZNVER5:
            m = BUSTER_WF_ISA_MASK_ZNVER5;
            break;
        case WF_OPT_ARCH_NATIVE:
            m = wf_opt_detect_native_isa_cold();
            break;
        default:
            m = BUSTER_WF_ISA_MASK_X86_64;
            break;
    }
    uint64_t on = cfg->isa_on;
    // Apply Clang/x86-64 transitive feature implications for explicit -m<isa> toggles.
    if ((on & (BUSTER_WF_ISA_AVX512VBMI | BUSTER_WF_ISA_AVX512VBMI2 | BUSTER_WF_ISA_AVX512BITALG)) != 0u)
    {
        on |= BUSTER_WF_ISA_AVX512BW;
    }
    if ((on & (BUSTER_WF_ISA_AVX512BW | BUSTER_WF_ISA_AVX512DQ | BUSTER_WF_ISA_AVX512CD | BUSTER_WF_ISA_AVX512VL |
               BUSTER_WF_ISA_AVX512VNNI | BUSTER_WF_ISA_AVX512VPOPCNTDQ | BUSTER_WF_ISA_AVX512IFMA | BUSTER_WF_ISA_AVX512BF16)) != 0u)
    {
        on |= BUSTER_WF_ISA_AVX512F;
    }
    if ((on & BUSTER_WF_ISA_AVX512F) != 0u)
    {
        on |= BUSTER_WF_ISA_AVX2 | BUSTER_WF_ISA_FMA | BUSTER_WF_ISA_F16C;
    }
    if ((on & BUSTER_WF_ISA_VPCLMULQDQ) != 0u)
    {
        on |= BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_PCLMUL;
    }
    if ((on & BUSTER_WF_ISA_VAES) != 0u)
    {
        on |= BUSTER_WF_ISA_AVX | BUSTER_WF_ISA_AES;
    }
    if ((on & (BUSTER_WF_ISA_AVX2 | BUSTER_WF_ISA_FMA | BUSTER_WF_ISA_F16C | BUSTER_WF_ISA_AVXVNNI)) != 0u)
    {
        on |= BUSTER_WF_ISA_AVX;
    }
    if ((on & BUSTER_WF_ISA_AVX) != 0u)
    {
        on |= BUSTER_WF_ISA_SSE4_2 | BUSTER_WF_ISA_XSAVE;
    }
    if ((on & BUSTER_WF_ISA_SSE4_2) != 0u)
    {
        on |= BUSTER_WF_ISA_SSE4_1 | BUSTER_WF_ISA_CRC32 | BUSTER_WF_ISA_POPCNT;
    }
    if ((on & BUSTER_WF_ISA_SSE4_1) != 0u)
    {
        on |= BUSTER_WF_ISA_SSSE3;
    }
    if ((on & BUSTER_WF_ISA_SSSE3) != 0u)
    {
        on |= BUSTER_WF_ISA_SSE3;
    }
    if ((on & BUSTER_WF_ISA_PCLMUL) != 0u)
    {
        on |= BUSTER_WF_ISA_SSE2;
    }
    // Reverse transitive cascade for explicit -mno-<isa> toggles (matching Clang 23.1.4).
    uint64_t off = cfg->isa_off;
    if ((off & BUSTER_WF_ISA_SSE3) != 0u)
    {
        off |= BUSTER_WF_ISA_SSSE3;
    }
    if ((off & BUSTER_WF_ISA_SSSE3) != 0u)
    {
        off |= BUSTER_WF_ISA_SSE4_1;
    }
    if ((off & BUSTER_WF_ISA_SSE4_1) != 0u)
    {
        off |= BUSTER_WF_ISA_SSE4_2;
    }
    if ((off & BUSTER_WF_ISA_SSE4_2) != 0u)
    {
        off |= BUSTER_WF_ISA_AVX;
    }
    if ((off & BUSTER_WF_ISA_PCLMUL) != 0u)
    {
        off |= BUSTER_WF_ISA_VPCLMULQDQ;
    }
    if ((off & BUSTER_WF_ISA_AES) != 0u)
    {
        off |= BUSTER_WF_ISA_VAES;
    }
    if ((off & BUSTER_WF_ISA_AVX) != 0u)
    {
        off |= BUSTER_WF_ISA_AVX2 | BUSTER_WF_ISA_FMA | BUSTER_WF_ISA_F16C | BUSTER_WF_ISA_AVXVNNI |
               BUSTER_WF_ISA_VPCLMULQDQ | BUSTER_WF_ISA_VAES;
    }
    if ((off & (BUSTER_WF_ISA_AVX2 | BUSTER_WF_ISA_FMA | BUSTER_WF_ISA_F16C)) != 0u)
    {
        off |= BUSTER_WF_ISA_AVX512F;
    }
    if ((off & BUSTER_WF_ISA_AVX512F) != 0u)
    {
        off |= BUSTER_WF_ISA_AVX512BW | BUSTER_WF_ISA_AVX512DQ | BUSTER_WF_ISA_AVX512CD | BUSTER_WF_ISA_AVX512VL |
               BUSTER_WF_ISA_AVX512VNNI | BUSTER_WF_ISA_AVX512VPOPCNTDQ | BUSTER_WF_ISA_AVX512IFMA |
               BUSTER_WF_ISA_AVX512BF16 | BUSTER_WF_ISA_AVX512VP2INTERSECT;
    }
    if ((off & BUSTER_WF_ISA_AVX512BW) != 0u)
    {
        off |= BUSTER_WF_ISA_AVX512VBMI | BUSTER_WF_ISA_AVX512VBMI2 | BUSTER_WF_ISA_AVX512BITALG;
    }
    m = (m | on) & ~off;
    m |= BUSTER_WF_ISA_SSE2;
    return m;
}

BUSTER_WF_COLD
static void wf_opt_seed_predefs_cold(WfEngine* eng, WfOptPredefKey key)
{
    wf_pp_define_cstr_line_cold(eng, "__SPMD_C__ 1");
    if (key.opt_level != WF_OPT_O0)
    {
        const uint32_t noinl_id = wf_pp_intern_raw(eng, (const uint8_t*)"__NO_INLINE__", 13u);
        if (!key.no_inline)
        {
            wf_pp_undef_id(eng, noinl_id);
        }
        wf_pp_define_cstr_line_cold(eng, "__OPTIMIZE__ 1");
        if (key.opt_level == WF_OPT_OS || key.opt_level == WF_OPT_OZ)
        {
            wf_pp_define_cstr_line_cold(eng, "__OPTIMIZE_SIZE__ 1");
        }
    }
    if (key.fast_math)
    {
        wf_pp_define_cstr_line_cold(eng, "__FAST_MATH__ 1");
        wf_pp_define_cstr_line_cold(eng, "__FINITE_MATH_ONLY__ 1");
        wf_pp_define_cstr_line_cold(eng, "__NO_MATH_ERRNO__ 1");
    }
    else if (key.no_math_errno)
    {
        wf_pp_define_cstr_line_cold(eng, "__NO_MATH_ERRNO__ 1");
    }
    if (key.pic)
    {
        wf_pp_define_cstr_line_cold(eng, "__PIC__ 2");
        wf_pp_define_cstr_line_cold(eng, "__pic__ 2");
    }
    else if (key.pie)
    {
        wf_pp_define_cstr_line_cold(eng, "__PIC__ 2");
        wf_pp_define_cstr_line_cold(eng, "__pic__ 2");
        wf_pp_define_cstr_line_cold(eng, "__PIE__ 2");
        wf_pp_define_cstr_line_cold(eng, "__pie__ 2");
    }

    // Baseline x86-64 macros come from the seeded predefines (#5611); the k8 tuning macros name only the
    // unspecialized x86-64 target, as clang omits them for x86-64-v2 and later.
    if (key.arch != WF_OPT_ARCH_X86_64)
    {
        const uint32_t k8s_id = wf_pp_intern_raw(eng, (const uint8_t*)"__k8", 4u);
        const uint32_t k8_id = wf_pp_intern_raw(eng, (const uint8_t*)"__k8__", 6u);
        wf_pp_undef_id(eng, k8s_id);
        wf_pp_undef_id(eng, k8_id);
    }

    typedef struct WfOptIsaMacro WfOptIsaMacro;
    struct WfOptIsaMacro
    {
        uint64_t bit;
        const char* def;
    };
    static const WfOptIsaMacro isa_macros[] = {
        { BUSTER_WF_ISA_SSE3, "__SSE3__ 1" },
        { BUSTER_WF_ISA_SSSE3, "__SSSE3__ 1" },
        { BUSTER_WF_ISA_SSE4_1, "__SSE4_1__ 1" },
        { BUSTER_WF_ISA_SSE4_2, "__SSE4_2__ 1" },
        { BUSTER_WF_ISA_POPCNT, "__POPCNT__ 1" },
        { BUSTER_WF_ISA_CX16, "__GCC_HAVE_SYNC_COMPARE_AND_SWAP_16 1" },
        { BUSTER_WF_ISA_LAHF_SAHF, "__LAHF_SAHF__ 1" },
        { BUSTER_WF_ISA_CRC32, "__CRC32__ 1" },
        { BUSTER_WF_ISA_AVX, "__AVX__ 1" },
        { BUSTER_WF_ISA_AVX2, "__AVX2__ 1" },
        { BUSTER_WF_ISA_BMI, "__BMI__ 1" },
        { BUSTER_WF_ISA_BMI2, "__BMI2__ 1" },
        { BUSTER_WF_ISA_FMA, "__FMA__ 1" },
        { BUSTER_WF_ISA_F16C, "__F16C__ 1" },
        { BUSTER_WF_ISA_LZCNT, "__LZCNT__ 1" },
        { BUSTER_WF_ISA_MOVBE, "__MOVBE__ 1" },
        { BUSTER_WF_ISA_XSAVE, "__XSAVE__ 1" },
        { BUSTER_WF_ISA_AVX512F, "__AVX512F__ 1" },
        { BUSTER_WF_ISA_AVX512BW, "__AVX512BW__ 1" },
        { BUSTER_WF_ISA_AVX512CD, "__AVX512CD__ 1" },
        { BUSTER_WF_ISA_AVX512DQ, "__AVX512DQ__ 1" },
        { BUSTER_WF_ISA_AVX512VL, "__AVX512VL__ 1" },
        { BUSTER_WF_ISA_PCLMUL, "__PCLMUL__ 1" },
        { BUSTER_WF_ISA_VPCLMULQDQ, "__VPCLMULQDQ__ 1" },
        { BUSTER_WF_ISA_AVX512VBMI, "__AVX512VBMI__ 1" },
        { BUSTER_WF_ISA_AVX512VBMI2, "__AVX512VBMI2__ 1" },
        { BUSTER_WF_ISA_AVX512VNNI, "__AVX512VNNI__ 1" },
        { BUSTER_WF_ISA_AVX512BITALG, "__AVX512BITALG__ 1" },
        { BUSTER_WF_ISA_AVX512VPOPCNTDQ, "__AVX512VPOPCNTDQ__ 1" },
        { BUSTER_WF_ISA_AVX512IFMA, "__AVX512IFMA__ 1" },
        { BUSTER_WF_ISA_AVX512BF16, "__AVX512BF16__ 1" },
        { BUSTER_WF_ISA_AVX512VP2INTERSECT, "__AVX512VP2INTERSECT__ 1" },
        { BUSTER_WF_ISA_AVXVNNI, "__AVXVNNI__ 1" },
        { BUSTER_WF_ISA_GFNI, "__GFNI__ 1" },
        { BUSTER_WF_ISA_AES, "__AES__ 1" },
        { BUSTER_WF_ISA_VAES, "__VAES__ 1" },
        { BUSTER_WF_ISA_ADX, "__ADX__ 1" },
        { BUSTER_WF_ISA_SHA, "__SHA__ 1" },
        { BUSTER_WF_ISA_SSE4A, "__SSE4A__ 1" },
        { BUSTER_WF_ISA_FSGSBASE, "__FSGSBASE__ 1" },
        { BUSTER_WF_ISA_RDRND, "__RDRND__ 1" },
        { BUSTER_WF_ISA_RDSEED, "__RDSEED__ 1" },
        { BUSTER_WF_ISA_CLWB, "__CLWB__ 1" },
        { BUSTER_WF_ISA_CLFLUSHOPT, "__CLFLUSHOPT__ 1" },
        { BUSTER_WF_ISA_CLZERO, "__CLZERO__ 1" },
        { BUSTER_WF_ISA_PKU, "__PKU__ 1" },
        { BUSTER_WF_ISA_RDPID, "__RDPID__ 1" },
        { BUSTER_WF_ISA_RDPRU, "__RDPRU__ 1" },
        { BUSTER_WF_ISA_SHSTK, "__SHSTK__ 1" },
        { BUSTER_WF_ISA_INVPCID, "__INVPCID__ 1" },
        { BUSTER_WF_ISA_MWAITX, "__MWAITX__ 1" },
        { BUSTER_WF_ISA_PRFCHW, "__PRFCHW__ 1" },
        { BUSTER_WF_ISA_PREFETCHI, "__PREFETCHI__ 1" },
        { BUSTER_WF_ISA_WBNOINVD, "__WBNOINVD__ 1" },
        { BUSTER_WF_ISA_MOVDIRI, "__MOVDIRI__ 1" },
        { BUSTER_WF_ISA_MOVDIR64B, "__MOVDIR64B__ 1" },
        { BUSTER_WF_ISA_XSAVEOPT, "__XSAVEOPT__ 1" },
        { BUSTER_WF_ISA_XSAVEC, "__XSAVEC__ 1" },
        { BUSTER_WF_ISA_XSAVES, "__XSAVES__ 1" },
        { BUSTER_WF_ISA_ZNVER5_TUNE, "__znver5__ 1" },
    };
    const uint64_t isa = key.isa_mask;
    eng->target_cx16 = (isa & BUSTER_WF_ISA_CX16) != 0u;
    for (uint32_t i = 0u; i < (uint32_t)(sizeof(isa_macros) / sizeof(isa_macros[0])); i += 1u)
    {
        if ((isa & isa_macros[i].bit) != 0u)
        {
            wf_pp_define_cstr_line_cold(eng, isa_macros[i].def);
        }
    }
    if ((isa & BUSTER_WF_ISA_ZNVER5_TUNE) != 0u)
    {
        wf_pp_define_cstr_line_cold(eng, "__znver5 1");
        wf_pp_define_cstr_line_cold(eng, "__tune_znver5__ 1");
    }
}

BUSTER_WF_COLD
static void wf_opt_apply_pragma_stdc_cold(WfEngine* eng, uint32_t code)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL)
    {
        const uint32_t which = code & 3u;
        const uint32_t val = (code >> 2) & 3u;
        if (which == BUSTER_WF_OPT_STDC_FP_CONTRACT)
        {
            if (val == BUSTER_WF_OPT_STDC_VAL_ON)
            {
                opt->cur_fp_contract = WF_OPT_FP_CONTRACT_ON;
            }
            else if (val == BUSTER_WF_OPT_STDC_VAL_OFF)
            {
                opt->cur_fp_contract = WF_OPT_FP_CONTRACT_OFF;
            }
            else
            {
                opt->cur_fp_contract = opt->cfg.fp_contract;
            }
        }
        else if (which == BUSTER_WF_OPT_STDC_FENV_ACCESS)
        {
            opt->cur_fenv_access = (val == BUSTER_WF_OPT_STDC_VAL_ON) ? 1u : 0u;
        }
    }
}

// ---------------------------------------------------------------------------
// 2. Fallback Compatibility Contract (Opt-1.4)
// ---------------------------------------------------------------------------

BUSTER_WF_COLD
static bool wf_opt_check_lowering_compat(const WfOptCfg* cfg, bool serial, const char** out_reason)
{
    bool ok = true;
    const char* reason = NULL;
    if (cfg->pic)
    {
        ok = false;
        reason = "-fPIC is incompatible with -O0 fallback emission";
    }
    else if (cfg->pie)
    {
        ok = false;
        reason = "-fPIE is incompatible with -O0 fallback emission";
    }
    else if (cfg->debug_info)
    {
        ok = false;
        reason = "-g debug info is incompatible with -O0 fallback emission";
    }
    else if (cfg->fast_math)
    {
        ok = false;
        reason = "-ffast-math is incompatible with -O0 fallback emission";
    }
    else if (serial && cfg->fp_contract == WF_OPT_FP_CONTRACT_FAST)
    {
        ok = false;
        reason = "-ffp-contract=fast is incompatible with -O0 fallback emission";
    }
    if (out_reason != NULL)
    {
        *out_reason = reason;
    }
    return ok;
}

static inline bool wf_opt_fn_in_bisect(const WfOptCfg* cfg, uint32_t fn_index)
{
    return !cfg->bisect_active || (fn_index >= cfg->bisect_lo && fn_index <= cfg->bisect_hi);
}

// ---------------------------------------------------------------------------
// 2b. Vectors wider than 16 bytes with an AVX target (#5849)
// ---------------------------------------------------------------------------

// The psABI's class of the vector, struct or union SID, which has more than 16 bytes: one ymm or zmm register where the target
// has it, and else memory. An aggregate takes the register if its first eightbyte is SSE and every other one is SSEUP once all
// of its members are merged (3.2.3), with post-merger cleanup applied to every nested aggregate larger than 16 bytes (Steps 4
// and 5(c)): each such struct or union must itself hold a vector of its own size at offset 0. An empty member or an array of no
// elements has no class. *IN_ARRAY says that the vector is an array's element, whose address needs no `&`. Where clang differs
// from that (it puts a union of a vector and int[8] in a register, and a vector beside an empty member in memory), gcc doesn't.
typedef struct WfOptWideFrame WfOptWideFrame;
struct WfOptWideFrame
{
    uint32_t id;
    uint32_t idx;
    uint32_t off;
    bool is_arr;
    uint8_t wide_size;
    bool has_whole;
};

BUSTER_WF_COLD_END
static bool wf_opt_wide_grow_stack_cold(
    WfEngine* eng, WfOptWideFrame** stk_io, const WfOptWideFrame* inline_buf, uint32_t* cap_io, uint32_t depth, size_t* bytes_io)
{
    const uint32_t new_cap = *cap_io < 128u ? 256u : (*cap_io * 2u);
    const size_t new_bytes = (size_t)new_cap * sizeof(WfOptWideFrame);
    void* const m = mmap(NULL, new_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool ok = m != MAP_FAILED;
    if (ok)
    {
        memcpy(m, *stk_io, (size_t)depth * sizeof(WfOptWideFrame));
        if (*stk_io != inline_buf)
        {
            (void)munmap(*stk_io, *bytes_io);
        }
        *stk_io = (WfOptWideFrame*)m;
        *cap_io = new_cap;
        *bytes_io = new_bytes;
    }
    else
    {
        wf_fail_cold(eng, "no memory for SysV wide ABI classification");
    }
    return ok;
}

BUSTER_WF_COLD_END
static uint64_t* wf_opt_wide_alloc_seen_cold(WfEngine* eng, size_t* bytes_io)
{
    const size_t bytes = ((size_t)eng->struct_count + 1u) * 2u * sizeof(uint64_t);
    void* const m = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    uint64_t* out = NULL;
    if (m != MAP_FAILED)
    {
        *bytes_io = bytes;
        out = (uint64_t*)m;
    }
    else
    {
        wf_fail_cold(eng, "no memory for SysV wide ABI classification");
    }
    return out;
}

BUSTER_WF_COLD
static uint32_t wf_opt_wide_class_cold(WfEngine* eng, uint32_t sid, bool* in_array)
{
    WfOptWideFrame stack_buf[32]; // the next member or element of each open aggregate, and where it sits
    WfOptWideFrame* stack = stack_buf;
    uint32_t cap = 32u;
    size_t stack_bytes = 0u;
    uint64_t* seen = NULL;
    size_t seen_bytes = 0u;
    uint32_t seen_limit = 0u;
    uint32_t steps = 0u;
    uint32_t depth = 0u;
    const uint32_t size = eng->structs[sid].size;
    const uint64_t isa = eng->opt != NULL ? eng->opt->cfg.isa_mask : 0u;
    bool fits = (size == 32u && (isa & BUSTER_WF_ISA_AVX) != 0u) || (size == 64u && (isa & BUSTER_WF_ISA_AVX512F) != 0u);
    bool whole = false; // the root type covers the requested width, subject to each frame's own check
    uint32_t item = BUSTER_WF_TY_STRUCT | (sid << BUSTER_WF_TY_ID_SHIFT);
    uint32_t off = 0u;
    bool have_item = fits;
    while (fits && (have_item || depth > 0u))
    {
        steps += 1u;
        if (BUSTER_UNLIKELY(steps == 64u && seen == NULL))
        {
            seen_limit = eng->struct_count;
            seen = wf_opt_wide_alloc_seen_cold(eng, &seen_bytes);
            if (seen == NULL)
            {
                fits = false;
                break;
            }
        }
        if (!have_item)
        {
            WfOptWideFrame* const top = &stack[depth - 1u];
            if (top->is_arr)
            {
                const WfArrayInfo ai = eng->arr_info[top->id];
                if (top->idx >= ai.elem_count)
                {
                    depth -= 1u;
                }
                else
                {
                    item = ai.elem_type;
                    off = top->off + top->idx * ai.elem_stride;
                    top->idx += 1u;
                    have_item = true;
                }
            }
            else if (top->idx == 0u)
            {
                fits = top->wide_size == 0 || top->has_whole;
                depth -= 1u;
            }
            else
            {
                const WfStructField* const sf = &eng->struct_fields[top->idx];
                top->idx = sf->next_field;
                item = sf->field_type;
                off = top->off + sf->byte_off;
                have_item = !wf_ty_is_bitfield(item);
                fits = have_item; // a bit-field is INTEGER, and one of no bits isn't in the list
            }
        }
        else if ((item & BUSTER_WF_TY_ARRAY) != 0u)
        {
            const uint32_t aid = wf_ty_arr_id(item);
            fits = aid != 0u && aid <= eng->arr_count;
            if (fits)
            {
                const WfArrayInfo ai = eng->arr_info[aid];
                if (ai.elem_count == 0u)
                {
                    const uint32_t al = wf_type_align(eng, item);
                    fits = al <= 1u || (off & (al - 1u)) == 0u;
                    have_item = false;
                }
                else if (ai.elem_count == 1u || ai.total_bytes == 0u)
                {
                    item = ai.elem_type;
                    have_item = true;
                    *in_array = *in_array || ai.total_bytes > 16u;
                }
                else
                {
                    // More than one element has to be inside the first eightbyte, where each element is checked.
                    fits = off + ai.total_bytes <= 8u &&
                           (BUSTER_LIKELY(depth < cap) ||
                            wf_opt_wide_grow_stack_cold(eng, &stack, stack_buf, &cap, depth, &stack_bytes));
                    have_item = false;
                    if (fits)
                    {
                        stack[depth] = (WfOptWideFrame){
                            .id = aid,
                            .idx = 0u,
                            .off = off,
                            .is_arr = true,
                            .wide_size = 0,
                            .has_whole = false,
                        };
                        depth += 1u;
                    }
                }
            }
        }
        else if ((item & (BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_PTR_MASK)) == BUSTER_WF_TY_STRUCT)
        {
            const uint32_t id = (item & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            have_item = false;
            fits = id != 0u && id <= eng->struct_count;
            if (fits)
            {
                wf_ensure_struct_parsed(eng, id);
                WfStructInfo si = eng->structs[id];
                uint32_t eff_item = item;
                if (wf_si_is_atomic(&si) && si.first_field == 0u)
                {
                    const uint32_t usid = (si.vec_elem_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                    if (usid != 0u && usid <= eng->struct_count)
                    {
                        eff_item = si.vec_elem_ty;
                        si = eng->structs[usid];
                    }
                }
                const uint32_t need = depth > 0 ? (uint32_t)stack[depth - 1].wide_size : size;
                const bool wide_ok = (si.size == 32 && (isa & BUSTER_WF_ISA_AVX) != 0) ||
                                     (si.size == 64 && (isa & BUSTER_WF_ISA_AVX512F) != 0);
                bool push_struct = false;
                if (si.is_vector)
                {
                    // One of 4 bytes or fewer is INTEGER, one of a single double is MEMORY (#6048), and of __int128 lanes only
                    // 16 bytes go in a register.
                    const uint32_t lane = wf_vec_elem_ty(eng, eff_item);
                    fits = si.size == 0u ||
                           (off == 0u && (si.size == 8u ? !wf_ty_is_f64(lane) : si.size == 16u || (wide_ok && si.size <= need && !wf_ty_is_i128(lane))));
                }
                else if (wf_si_is_complex(&si))
                {
                    fits = si.size == 8u && off == 0u; // float _Complex
                }
                else if (si.size > 16 || si.first_field != 0u)
                {
                    fits = si.size <= 16 || (wide_ok && off == 0 && (si.complete & 1) != 0 && si.first_field != 0 && si.size <= need);
                    push_struct = fits;
                }
                // Count a matching member even when its type was visited earlier. A child that fails its own check
                // stops the walk before the parent can use this mark.
                if (fits && si.size > 16 && si.size == need)
                {
                    if (depth == 0)
                    {
                        whole = true;
                    }
                    else
                    {
                        stack[depth - 1].has_whole = true;
                    }
                }
                if (push_struct)
                {
                    bool visit = true;
                    if (BUSTER_UNLIKELY(seen != NULL) && id <= seen_limit && off <= 64u)
                    {
                        const size_t slot = (size_t)id * 2u + (off >> 6);
                        const uint64_t bit = UINT64_C(1) << (off & 63u);
                        visit = (seen[slot] & bit) == 0u;
                        seen[slot] |= bit;
                    }
                    if (visit)
                    {
                        fits = BUSTER_LIKELY(depth < cap) ||
                               wf_opt_wide_grow_stack_cold(eng, &stack, stack_buf, &cap, depth, &stack_bytes);
                        if (fits)
                        {
                            stack[depth] = (WfOptWideFrame){
                                .id = id,
                                .idx = si.first_field,
                                .off = off,
                                .is_arr = false,
                                .wide_size = si.size > 16 ? (uint8_t)si.size : 0,
                                .has_whole = false,
                            };
                            depth += 1u;
                        }
                    }
                }
            }
        }
        else
        {
            const uint32_t bytes = wf_ty_is_f64(item) ? 8u : 4u;
            have_item = false;
            fits = wf_ty_is_float128(item) ? off == 0u : wf_ty_is_float(item) && !wf_ty_is_ldouble(item) && off + bytes <= 8u && (off & (bytes - 1u)) == 0u;
        }
    }
    if (BUSTER_UNLIKELY(stack != stack_buf))
    {
        (void)munmap(stack, stack_bytes);
    }
    if (BUSTER_UNLIKELY(seen != NULL))
    {
        (void)munmap(seen, seen_bytes);
    }
    return fits && whole ? WF_SYSV_WIDE : WF_SYSV_MEMORY;
}

// ---------------------------------------------------------------------------
// 3. Opt Arena Allocation & Lifecycle (Opt-1.2)
// ---------------------------------------------------------------------------

static inline size_t wf_opt_align_up(size_t off, size_t align)
{
    return (off + (align - 1u)) & ~(align - 1u);
}

// Resolves the 128-bit baseline TU target feature mask from WfOptCfg (-march= and -m<isa>/-mno-<isa>) (#6252).
BUSTER_WF_COLD
static WfTargetMask wf_opt_tu_target_mask_cold(const WfOptCfg* cfg)
{
    static const struct
    {
        uint64_t bit;
        const char* name;
    } isa_names[] = {
        { BUSTER_WF_ISA_SSE3, "sse3" },
        { BUSTER_WF_ISA_SSSE3, "ssse3" },
        { BUSTER_WF_ISA_SSE4_1, "sse4.1" },
        { BUSTER_WF_ISA_SSE4_2, "sse4.2" },
        { BUSTER_WF_ISA_POPCNT, "popcnt" },
        { BUSTER_WF_ISA_CX16, "cx16" },
        { BUSTER_WF_ISA_CRC32, "crc32" },
        { BUSTER_WF_ISA_LAHF_SAHF, "sahf" },
        { BUSTER_WF_ISA_AVX, "avx" },
        { BUSTER_WF_ISA_AVX2, "avx2" },
        { BUSTER_WF_ISA_BMI, "bmi" },
        { BUSTER_WF_ISA_BMI2, "bmi2" },
        { BUSTER_WF_ISA_FMA, "fma" },
        { BUSTER_WF_ISA_F16C, "f16c" },
        { BUSTER_WF_ISA_LZCNT, "lzcnt" },
        { BUSTER_WF_ISA_MOVBE, "movbe" },
        { BUSTER_WF_ISA_XSAVE, "xsave" },
        { BUSTER_WF_ISA_AVX512F, "avx512f" },
        { BUSTER_WF_ISA_AVX512BW, "avx512bw" },
        { BUSTER_WF_ISA_AVX512CD, "avx512cd" },
        { BUSTER_WF_ISA_AVX512DQ, "avx512dq" },
        { BUSTER_WF_ISA_AVX512VL, "avx512vl" },
        { BUSTER_WF_ISA_PCLMUL, "pclmul" },
        { BUSTER_WF_ISA_VPCLMULQDQ, "vpclmulqdq" },
        { BUSTER_WF_ISA_AVX512VBMI, "avx512vbmi" },
        { BUSTER_WF_ISA_AVX512VBMI2, "avx512vbmi2" },
        { BUSTER_WF_ISA_AVX512VNNI, "avx512vnni" },
        { BUSTER_WF_ISA_AVX512BITALG, "avx512bitalg" },
        { BUSTER_WF_ISA_AVX512VPOPCNTDQ, "avx512vpopcntdq" },
        { BUSTER_WF_ISA_AVX512IFMA, "avx512ifma" },
        { BUSTER_WF_ISA_AVX512BF16, "avx512bf16" },
        { BUSTER_WF_ISA_AVX512VP2INTERSECT, "avx512vp2intersect" },
        { BUSTER_WF_ISA_AVXVNNI, "avxvnni" },
        { BUSTER_WF_ISA_GFNI, "gfni" },
        { BUSTER_WF_ISA_AES, "aes" },
        { BUSTER_WF_ISA_VAES, "vaes" },
        { BUSTER_WF_ISA_ADX, "adx" },
        { BUSTER_WF_ISA_SHA, "sha" },
        { BUSTER_WF_ISA_SSE4A, "sse4a" },
        { BUSTER_WF_ISA_PRFCHW, "prfchw" },
        { BUSTER_WF_ISA_FSGSBASE, "fsgsbase" },
        { BUSTER_WF_ISA_RDRND, "rdrnd" },
        { BUSTER_WF_ISA_RDSEED, "rdseed" },
        { BUSTER_WF_ISA_RDPID, "rdpid" },
        { BUSTER_WF_ISA_CLFLUSHOPT, "clflushopt" },
        { BUSTER_WF_ISA_CLWB, "clwb" },
        { BUSTER_WF_ISA_MOVDIRI, "movdiri" },
        { BUSTER_WF_ISA_MOVDIR64B, "movdir64b" },
        { BUSTER_WF_ISA_XSAVEOPT, "xsaveopt" },
        { BUSTER_WF_ISA_XSAVEC, "xsavec" },
        { BUSTER_WF_ISA_XSAVES, "xsaves" },
    };
    const uint32_t n = (uint32_t)(sizeof(isa_names) / sizeof(isa_names[0]));
    WfTargetMask m = wf_target_x86_64_base;
    const char* cpu_name = NULL;
    if (cfg->arch == WF_OPT_ARCH_V2)
    {
        cpu_name = "x86-64-v2";
    }
    else if (cfg->arch == WF_OPT_ARCH_V3)
    {
        cpu_name = "x86-64-v3";
    }
    else if (cfg->arch == WF_OPT_ARCH_V4)
    {
        cpu_name = "x86-64-v4";
    }
    else if (cfg->arch == WF_OPT_ARCH_ZNVER5)
    {
        cpu_name = "znver5";
    }
    if (cpu_name != NULL)
    {
        const WfTargetCpuEntry* const cpu = wf_target_lookup_cpu_cold((const uint8_t*)cpu_name, (uint32_t)strlen(cpu_name));
        if (cpu != NULL)
        {
            m = cpu->on;
        }
    }
    else if (cfg->arch == WF_OPT_ARCH_NATIVE)
    {
        m = wf_target_host_mask_cold();
    }
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        if ((cfg->isa_on & isa_names[i].bit) != 0u)
        {
            m = wf_target_apply_name_cold(m, isa_names[i].name, true);
        }
    }
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        if ((cfg->isa_off & isa_names[i].bit) != 0u)
        {
            m = wf_target_apply_name_cold(m, isa_names[i].name, false);
        }
    }
    return wf_target_apply_post_rules_cold(m);
}

BUSTER_WF_COLD
static bool wf_opt_init_cold(WfEngine* eng, WfOptCtx* opt, const WfOptCfg* cfg)
{
    bool ok = true;
    memset(opt, 0, sizeof(*opt));
    opt->cfg = *cfg;
    opt->cfg.isa_mask = wf_opt_resolve_isa_mask_cold(&opt->cfg);
    eng->target_cx16 = (opt->cfg.isa_mask & BUSTER_WF_ISA_CX16) != 0u;
    eng->tu_target_mask = wf_opt_tu_target_mask_cold(&opt->cfg);
    if (!opt->cfg.strict_aliasing_explicit)
    {
        opt->cfg.strict_aliasing = (opt->cfg.opt_level == WF_OPT_O2 || opt->cfg.opt_level == WF_OPT_O3 ||
                                    opt->cfg.opt_level == WF_OPT_OS || opt->cfg.opt_level == WF_OPT_OZ);
    }
    opt->cur_fp_contract = opt->cfg.fp_contract;
    opt->cur_fenv_access = 0u;

    // The units of a batch are small as a rule, and a large one asks for huge pages itself (wf_opt_begin_unit_cold).
    const bool use_huge = (eng->use_dense_huge && !eng->batch_mode) || eng->lazy_static_fns;
    WfOptUnitStore* const s = &opt->store;
    s->tok_cap = BUSTER_WF_OPT_TOK_CAP_DEFAULT;
    s->tok_huge = use_huge;
    s->fn_cap = BUSTER_WF_MAX_IDENTS; // each has a name, and only pages that are written take memory (#6396)
    s->param_cap = BUSTER_WF_OPT_MAX_PARAMS;
    s->line_span_cap = BUSTER_WF_OPT_MAX_LINE_SPANS;
    s->name_cap = BUSTER_WF_OPT_MAX_NAME_LOG;
    s->fallback_ref_cap = BUSTER_WF_OPT_MAX_FALLBACK_REFS;
    opt->ident_meta_cap = BUSTER_WF_MAX_IDENTS;
    opt->sym_seen_cap = BUSTER_WF_MAX_SYMS;

    // Single contiguous MAP_NORESERVE slab (1 mmap + 1 madvise + 1 munmap -> zero extra VMA churn).
    size_t off = 0u;
    const size_t off_tok = off;
    const size_t sz_tok = wf_opt_align_up((size_t)s->tok_cap * 5u, 4096u);
    off += sz_tok;
    const size_t off_fns = off;
    off = wf_opt_align_up(off + (size_t)s->fn_cap * sizeof(WfOptFnDesc), 4096u);
    const size_t off_params = off;
    off = wf_opt_align_up(off + (size_t)s->param_cap * 2u * sizeof(uint32_t), 4096u);
    const size_t off_lines = off;
    off = wf_opt_align_up(off + (size_t)s->line_span_cap * sizeof(WfOptLineSpan), 4096u);
    const size_t off_nlog = off;
    off = wf_opt_align_up(off + (size_t)s->name_cap * sizeof(WfOptNameLog), 4096u);
    const size_t off_nis = off;
    off = wf_opt_align_up(off + (size_t)BUSTER_WF_MAX_IDENTS + 1u, 4096u);
    const size_t off_sfrom = off;
    off = wf_opt_align_up(off + (size_t)BUSTER_WF_MAX_STRUCTS * sizeof(uint32_t), 4096u);
    const size_t off_frefs = off;
    off = wf_opt_align_up(off + (size_t)s->fallback_ref_cap * sizeof(uint32_t), 4096u);
    const size_t off_imeta = off;
    off = wf_opt_align_up(off + (size_t)opt->ident_meta_cap * sizeof(WfOptIdentMeta), 4096u);
    const size_t off_dident = off;
    off = wf_opt_align_up(off + (size_t)opt->ident_meta_cap * sizeof(uint32_t), 4096u);
    const size_t off_sgen = off;
    off = wf_opt_align_up(off + (size_t)opt->sym_seen_cap * sizeof(uint32_t), 4096u);

    const size_t huge = (size_t)(UINT64_C(2) << 20);
    const size_t raw_sz = off + huge;
    void* const raw = mmap(NULL, raw_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (raw == MAP_FAILED)
    {
        ok = false;
    }
    else
    {
        uint8_t* const base = (uint8_t*)(((uintptr_t)raw + huge - 1u) & ~(uintptr_t)(huge - 1u));
        (void)madvise(raw, raw_sz, MADV_NOHUGEPAGE);
        if (use_huge)
        {
            (void)madvise(base + off_tok, sz_tok, MADV_HUGEPAGE);
        }
        opt->slab_raw = (uint8_t*)raw;
        opt->slab_raw_bytes = raw_sz;
        opt->slab_base = base;
        opt->slab_bytes = off;
        s->tok_data = (uint32_t*)(base + off_tok);
        s->tok_kind = base + off_tok + (size_t)s->tok_cap * 4u;
        s->fns = (WfOptFnDesc*)(base + off_fns);
        s->param_ids = (uint32_t*)(base + off_params);
        s->param_wf_tys = s->param_ids + s->param_cap;
        s->line_spans = (WfOptLineSpan*)(base + off_lines);
        s->name_log = (WfOptNameLog*)(base + off_nlog);
        s->name_is = base + off_nis;
        s->name_fn = BUSTER_WF_OPT_NAMES_END;
        s->fallback_refs = (uint32_t*)(base + off_frefs);
        opt->ident_meta = (WfOptIdentMeta*)(base + off_imeta);
        opt->struct_from = (uint32_t*)(base + off_sfrom);
        opt->dirty_idents = (uint32_t*)(base + off_dident);
        opt->sym_seen_gen = (uint32_t*)(base + off_sgen);

        opt->initialized = true;
        eng->opt = opt;
    }
    return ok;
}

#if BUSTER_WF_OPT_CODEGEN
typedef struct WfOptCodegen WfOptCodegen;
static WfOptCodegen wf_opt_cg;
static bool wf_opt_codegen_try(WfOptCodegen* cg, WfEngine* eng, WfOptFnDesc* fn, uint8_t* own_kind, uint32_t* own_data, const char** why);
static void wf_opt_codegen_check_left(WfOptCodegen* cg, WfEngine* eng, const WfOptFnDesc* fn, uint8_t* own_kind, uint32_t* own_data);
static bool wf_opt_codegen_is_left(const WfOptCodegen* cg, const WfOptFnDesc* fn);
static bool wf_opt_codegen_waits(WfOptCodegen* cg, WfEngine* eng, WfOptFnDesc* fn, uint8_t* own_kind, uint32_t* own_data);
static void wf_opt_codegen_end(WfOptCodegen* cg);
static void wf_opt_codegen_destroy(WfOptCodegen* cg);
static bool wf_opt_codegen_lacked_memory(const WfOptCodegen* cg);
#endif

BUSTER_WF_COLD
static void wf_opt_destroy_cold(WfEngine* eng)
{
#if BUSTER_WF_OPT_CODEGEN
    wf_opt_codegen_destroy(&wf_opt_cg);
#endif
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL)
    {
        if (opt->store.tok_owned && opt->store.tok_data != NULL)
        {
            (void)munmap(opt->store.tok_data, (size_t)opt->store.tok_cap * 5u);
        }
        if (opt->slab_raw != NULL && opt->slab_raw_bytes != 0u)
        {
            (void)munmap(opt->slab_raw, opt->slab_raw_bytes);
        }
        memset(opt, 0, sizeof(*opt));
        eng->opt = NULL;
    }
}

static inline void wf_opt_touch_ident(WfOptCtx* opt, uint32_t id)
{
    const WfOptIdentMeta* const m = &opt->ident_meta[id];
    if ((m->attr_flags | m->latest_name_log) == 0u &&
        opt->dirty_ident_count < opt->ident_meta_cap)
    {
        opt->dirty_idents[opt->dirty_ident_count++] = id;
    }
}

static void wf_opt_reset_unit_cold(WfEngine* eng)
{
    eng->jumps.stored = NULL;
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->initialized)
    {
        // O(touched) sparse unit reset via dirty lists (avoids full ident_meta memset on multi-unit batches like musl1336).
        WfOptUnitStore* const s = &opt->store;
        if (opt->dirty_ident_count < opt->ident_meta_cap)
        {
            for (uint32_t i = 0u; i < opt->dirty_ident_count; i += 1u)
            {
                opt->ident_meta[opt->dirty_idents[i]] = (WfOptIdentMeta){ 0 };
            }
        }
        else
        {
            const uint32_t icnt = eng->ident_count + 1u;
            if (icnt <= opt->ident_meta_cap)
            {
                memset(opt->ident_meta, 0, (size_t)icnt * sizeof(WfOptIdentMeta));
            }
        }
        opt->dirty_ident_count = 0u;
        // What this unit has captured lies behind the next one's tokens if that has fewer, also where it failed before it needed that room.
        s->tok_tail_dirty = s->tok_tail_dirty || s->tok_kind_used != 0u;
        s->tok_kind_used = 0u;
        s->tok_data_used = 0u;
        s->tok_longest = 0u;
        s->fn_count = 0u;
        s->always_inline = false;
        s->weak_in_body = false;
        s->asm_in_body = false;
        s->param_used = 0u;
        s->line_span_used = 0u;
        s->name_count = 0u;
        s->name_at = 0u;
        s->name_fn = BUSTER_WF_OPT_NAMES_END;
        s->name_mark = 0u;
        s->name_own = 0u;
        s->name_stored = 0u;
        s->name_max = 0u;
        s->name_top = 0u;
        memset(s->name_is, 0, (size_t)s->name_most + 1u);
        s->name_most = 0u;
        s->name_marked = 0u;
        s->name_floor = 0u;
        s->name_seen[0] = 0u;
        s->name_seen[1] = 0u;
        s->name_sid = 0u;
        memset(opt->struct_from, 0, ((size_t)s->late_sid + 1u) * sizeof(uint32_t));
        s->late_sid = 0u;
        s->fallback_ref_used = 0u;
        opt->cur_fp_contract = opt->cfg.fp_contract;
        opt->cur_fenv_access = 0u;
        opt->capture_active = false;
        opt->unit_finished = false;
        opt->emitting_fallback = false;
        opt->b1_lacks = 0u;
        opt->fallback_diag[0] = '\0';
        memset(&opt->stats, 0, sizeof(opt->stats));
    }
}

// Whether the units' functions are captured.
static bool wf_opt_captures(const WfOptCtx* opt)
{
    return opt != NULL && opt->initialized && opt->cfg.opt_active && (opt->cfg.opt_level != WF_OPT_O0 || opt->cfg.force_capture);
}

static void wf_opt_begin_unit_cold(WfEngine* eng)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->initialized && opt->cfg.opt_active)
    {
        opt->capture_active = wf_opt_captures(opt);
        opt->unit_finished = false;
        opt->emitting_fallback = false;
        opt->fallback_diag[0] = '\0';
        if (opt->capture_active)
        {
            // Promote packed token store to 2 MB THP on large single-TU compiles (>= 1 MB source) to cut minor faults.
            WfOptUnitStore* const s = &opt->store;
            if (!s->tok_huge && eng->src_len >= (1u << 20))
            {
                (void)madvise(s->tok_data, (size_t)s->tok_cap * 5u, MADV_HUGEPAGE);
                s->tok_huge = true;
            }
            s->foreach_id = wf_pp_intern_raw(eng, (const uint8_t*)"_Foreach", 8u);
        }
    }
}

static inline bool wf_opt_should_capture(const WfEngine* eng)
{
    return eng->opt != NULL && eng->opt->capture_active;
}

// ---------------------------------------------------------------------------
// 4. The names of a function's definition
// ---------------------------------------------------------------------------

// Identifiers to be marked in WfOptUnitStore.name_is. A vector more can be written behind them.
#define BUSTER_WF_OPT_NAME_LATE 1024u
typedef struct WfOptLateNames WfOptLateNames;
struct WfOptLateNames
{
    uint32_t count;
    uint32_t ids[BUSTER_WF_OPT_NAME_LATE + 16u];
};

static void wf_opt_mark_late_names(WfOptUnitStore* s, WfOptLateNames* late)
{
    for (uint32_t i = 0u; i < late->count; i += 1u)
    {
        s->name_is[late->ids[i]] = 1u;
    }
    late->count = 0u;
}

// Marks the identifiers above name_floor among the N tokens at KINDS and DATAS, which may be read a vector further, at the latest when LATE is
// marked. How many a vector has can't be predicted, so they are written there first.
static void wf_opt_mark_names(WfOptUnitStore* s, WfOptLateNames* late, const uint8_t* kinds, const uint32_t* datas, uint32_t n)
{
    const __m128i ident = _mm_set1_epi8((char)WF_TOK_IDENT);
    const __m512i floor = _mm512_set1_epi32((int)s->name_floor);
    for (uint32_t i = 0u; i < n; i += 16u)
    {
        const __m512i data = _mm512_loadu_si512((const void*)(datas + i));
        const __mmask16 live = (__mmask16)_bzhi_u32(0xffffu, n - i < 16u ? n - i : 16u);
        const __mmask16 m = _mm_mask_cmpeq_epi8_mask(live, _mm_loadu_si128((const __m128i*)(const void*)(kinds + i)), ident);
        const __mmask16 above = _mm512_mask_cmpgt_epu32_mask(m, data, floor);
        _mm512_storeu_si512((void*)(late->ids + late->count), _mm512_maskz_compress_epi32(above, data));
        late->count += (uint32_t)_mm_popcnt_u32(above);
        if (BUSTER_UNLIKELY(late->count > BUSTER_WF_OPT_NAME_LATE))
        {
            wf_opt_mark_late_names(s, late);
        }
    }
}

// The tokens of the parameter list that FN's entry reads again (wf_enter_vm_params_cold), from *AT in the lazy token store on. Returns how many.
static inline uint32_t wf_opt_entry_list(const WfEngine* eng, const WfOptFnDesc* fn, uint32_t* at)
{
    const uint32_t list = fn->wf_fn_flags >> BUSTER_WF_FN_VM_LIST_SHIFT;
    *at = list - 1u;
    return BUSTER_UNLIKELY(list != 0u) ? wf_vm_list_length_cold(eng, list - 1u) + 1u : 0u;
}

// Marks the names of the functions that were stored since the last time.
BUSTER_WF_COLD
static void wf_opt_mark_functions_cold(const WfEngine* eng, WfOptUnitStore* s)
{
    WfOptLateNames late;
    late.count = 0u;
    for (; s->name_marked < s->fn_count; s->name_marked += 1u)
    {
        const WfOptFnDesc* const fn = &s->fns[s->name_marked];
        wf_opt_mark_names(s, &late, s->tok_kind + fn->tok_off, s->tok_data + fn->data_off, fn->tok_count);
        if ((fn->flags & BUSTER_WF_OPT_FN_PARAMS_LAZY) != 0u)
        {
            wf_opt_mark_names(s, &late, eng->lazy_tok_k + fn->param_off, eng->lazy_tok_d + fn->param_off, fn->nparams);
        }
        uint32_t entry_list;
        const uint32_t entry_tokens = wf_opt_entry_list(eng, fn, &entry_list);
        if (BUSTER_UNLIKELY(entry_tokens != 0u))
        {
            wf_opt_mark_names(s, &late, eng->lazy_tok_k + entry_list, eng->lazy_tok_d + entry_list, entry_tokens);
        }
    }
    wf_opt_mark_late_names(s, &late);
}

// Whether a stored function names identifier ID, or may. The lexer numbers names as they appear, a batch of tokens at a time, so a name that
// is declared for the first time is mostly one of the last batches'. Only a question about such a one needs the marks.
static bool wf_opt_is_named(const WfEngine* eng, WfOptUnitStore* s, uint32_t id)
{
    const bool may_be = id <= s->name_floor;
    if (!may_be && s->name_marked < s->fn_count)
    {
        wf_opt_mark_functions_cold(eng, s);
    }
    return may_be || s->name_is[id] != 0u;
}

// What the attributes of a declaration of ID, LINK's BUSTER_WF_LINK_*, say about calls of it. They add up over the file.
static void wf_opt_note_attributes(WfEngine* eng, uint32_t id, uint32_t link)
{
    WfOptCtx* const opt = eng->opt;
    const uint32_t kept = link & (BUSTER_WF_LINK_NOINLINE | BUSTER_WF_LINK_COLD | BUSTER_WF_LINK_RETURNS_TWICE | BUSTER_WF_LINK_TARGET |
                                   BUSTER_WF_LINK_SIDE_EFFECT_FREE);
    if (opt != NULL && opt->capture_active && kept != 0u)
    {
        wf_opt_touch_ident(opt, id);
        opt->ident_meta[id].attr_flags |= kept;
    }
}

// Keeps what identifier ID means now, which the next write to the tables changes, for the functions stored so far.
BUSTER_WF_COLD
static void wf_opt_log_name_cold(WfEngine* eng, uint32_t id)
{
    WfOptCtx* const opt = eng->opt;
    WfOptUnitStore* const s = &opt->store;
    WfOptIdentMeta* const m = &opt->ident_meta[id];
    if (m->latest_name_log > s->name_stored || !wf_opt_is_named(eng, s, id))
    {
        // The last function doesn't see what it means now, or none names it.
    }
    else if (s->name_count == s->name_cap)
    {
        wf_fail_cold(eng, "too many declarations change what an earlier function names");
    }
    else
    {
        wf_opt_touch_ident(opt, id);
        s->name_log[s->name_count] = (WfOptNameLog){
            .id = id,
            .align = wf_object_align_code(eng, id),
            .bind = eng->binds[id],
            .tag = eng->tag_struct_id[id],
            .ex = (uint16_t)(eng->ident_ty_extra[id] & BUSTER_WF_TYPE_CODE_MASK),
            .proto = eng->fn_proto_idx[id],
            .before = m->latest_name_log,
        };
        s->name_count += 1u;
        s->name_at = s->name_count;
        s->name_mark = s->name_count;
        m->latest_name_log = s->name_count;
    }
}

// The bits of A name's binding that are the end of the file's in every function: a function's linkage, whether an external definition is
// needed, and where an object is.
static uint64_t wf_opt_bind_kept(WfBind a, WfBind b)
{
    const uint32_t objects = 1u << WF_SYM_GLOBAL_DATA | 1u << WF_SYM_GLOBAL_RODATA | 1u << WF_SYM_GLOBAL_BSS | 1u << WF_SYM_TLS;
    const uint32_t ka = wf_bind_sym_kind(a);
    const uint32_t kb = wf_bind_sym_kind(b);
    const bool are_objects = ka < 16u && kb < 16u && (objects >> ka & 1u) != 0u && (objects >> kb & 1u) != 0u;
    return are_objects ? ~((uint64_t)BUSTER_WF_TY_MASK << 8) : ka == WF_SYM_FUNC && kb == WF_SYM_FUNC ? BUSTER_WF_FUNC_LINKAGE_MASK : 0u;
}

// The declarations of one function have compatible types (C17 6.7p4), so a later one changes nothing for calls that have had a prototype, and
// one without a prototype changes nothing at all. A call before the first prototype has the default promotions.
BUSTER_WF_COLD
static void wf_opt_bind_changes_cold(WfEngine* eng, uint32_t id, WfBind val)
{
    const WfBind old = eng->binds[id];
    const bool functions = wf_bind_sym_kind(old) == WF_SYM_FUNC && wf_bind_sym_kind(val) == WF_SYM_FUNC;
    const bool same = functions ? wf_val_type(old) == wf_val_type(val) && (!wf_bind_fn_is_open(eng, old) || wf_bind_fn_is_open(eng, val))
                                : ((old ^ val) & ~wf_opt_bind_kept(old, val)) == 0u;
    if (!same)
    {
        wf_opt_log_name_cold(eng, id);
    }
}

// How many functions have been stored: a place in the file, for what a later declaration adds without changing a name.
static inline uint32_t wf_opt_stored_functions(const WfEngine* eng)
{
    return eng->opt != NULL ? eng->opt->store.fn_count : 0u;
}

// The function that the names are for, which sees what the first so many functions had before them; the end of the file sees everything.
static inline uint32_t wf_opt_reading_function(const WfEngine* eng)
{
    return eng->opt != NULL ? eng->opt->store.name_fn : BUSTER_WF_OPT_NAMES_END;
}

// Whether a declaration behind the place where the names are now changes identifier ID.
static inline bool wf_opt_changes_later(const WfEngine* eng, uint32_t id)
{
    return eng->opt != NULL && id < eng->opt->ident_meta_cap && eng->opt->ident_meta[id].latest_name_log > eng->opt->store.name_mark;
}

// Whether a stored function names identifier ID, or may. In all but the first file of a batch the numbers of names are in no order, so many
// a declaration in a header has one below name_max.
static inline bool wf_opt_name_is_stored(const WfEngine* eng, uint32_t id)
{
    const WfOptUnitStore* const s = eng->opt != NULL ? &eng->opt->store : NULL;
    return BUSTER_UNLIKELY(s != NULL && id <= s->name_max) && (s->name_marked < s->fn_count || id <= s->name_floor || s->name_is[id] != 0u);
}

static inline void wf_opt_bind_changes(WfEngine* eng, uint32_t id, WfBind val)
{
    if (wf_opt_name_is_stored(eng, id))
    {
        wf_opt_bind_changes_cold(eng, id, val);
    }
}

static inline void wf_opt_name_changes(WfEngine* eng, uint32_t id)
{
    if (wf_opt_name_is_stored(eng, id))
    {
        wf_opt_log_name_cold(eng, id);
    }
}

// Prototype VAL, or none, takes the place of the one that is stored for ID as tokens.
BUSTER_WF_COLD
static void wf_opt_proto_changes_cold(WfEngine* eng, uint32_t id, uint16_t val)
{
    const uint16_t old = eng->fn_proto_idx[id];
    const bool none = val != 0u && eng->lazy_protos[val].tok_len == 0u; // `int f();`
    if (old != 0u ? eng->lazy_protos[old].tok_len == 0u && !none
                  : val != 0u && (eng->binds[id] == 0u || (wf_bind_fn_is_open(eng, eng->binds[id]) && !none)))
    {
        wf_opt_log_name_cold(eng, id);
    }
}

static inline void wf_opt_proto_changes(WfEngine* eng, uint32_t id, uint16_t val)
{
    if (wf_opt_name_is_stored(eng, id))
    {
        wf_opt_proto_changes_cold(eng, id, val);
    }
}

// Whether function ID's new signature, of NPARAMS parameters, can't take the place of its signature SIG, which a stored function may need:
// one of them has no prototype.
BUSTER_WF_COLD
static bool wf_opt_keeps_sig(const WfEngine* eng, uint32_t id, uint32_t sig, uint32_t nparams, bool is_variadic)
{
    const bool stored = wf_opt_name_is_stored(eng, id) && sig != 0u && sig <= eng->fn_sig_count;
    return stored && (eng->fn_sigs[sig].nparams == 0u && wf_fn_sig_is_variadic(&eng->fn_sigs[sig])) != (nparams == 0u && is_variadic);
}

// The body of struct SID, or of the one with this TAG, follows at file scope. A function that is stored already may know it only without one.
static inline void wf_opt_struct_completes(WfEngine* eng, uint32_t sid, uint32_t tag)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && sid != 0u && (sid <= opt->store.name_sid || (tag != 0u && tag <= opt->store.name_max && wf_opt_is_named(eng, &opt->store, tag))) &&
        eng->local_scope_depth == 0u && eng->undo_count == 0u)
    {
        opt->struct_from[sid] = opt->store.fn_count;
        opt->store.late_sid = sid > opt->store.late_sid ? sid : opt->store.late_sid;
    }
}

// Whether the function that is being read comes before the body of struct SID, which the tables have.
static inline bool wf_opt_struct_is_late(const WfEngine* eng, uint32_t sid)
{
    return eng->opt != NULL && eng->opt->struct_from[sid] > eng->opt->store.name_fn;
}

#if BUSTER_WF_OPT_CODEGEN
BUSTER_WF_COLD static void wf_opt_forget_function_cold(uint32_t id);
#else
static inline void wf_opt_forget_function_cold(uint32_t id)
{
    BUSTER_UNUSED(id);
}
#endif

// Exchanges entry E with the tables.
BUSTER_WF_COLD
static void wf_opt_swap_name_cold(WfEngine* eng, WfOptNameLog* e)
{
    const WfOptNameLog now = {
        .id = e->id,
        .align = wf_object_align_code(eng, e->id),
        .bind = eng->binds[e->id],
        .tag = eng->tag_struct_id[e->id],
        .ex = (uint16_t)(eng->ident_ty_extra[e->id] & BUSTER_WF_TYPE_CODE_MASK),
        .proto = eng->fn_proto_idx[e->id],
        .before = e->before,
        .under = e->under,
    };
    const uint64_t kept = wf_opt_bind_kept(now.bind, e->bind);
    // A function's linkage only grows, and a block that declares it before the file does knows none of it.
    const uint64_t linkage = wf_bind_sym_kind(e->bind) == WF_SYM_FUNC ? e->bind & kept : 0u;
    eng->binds[e->id] = (e->bind & ~kept) | (now.bind & kept) | linkage;
    eng->tag_struct_id[e->id] = e->tag;
    eng->ident_ty_extra[e->id] = (uint16_t)((eng->ident_ty_extra[e->id] & ~BUSTER_WF_TYPE_CODE_MASK) | e->ex);
    eng->fn_proto_idx[e->id] = e->proto;
    wf_set_object_align_code(eng, e->id, e->align);
    wf_opt_forget_function_cold(e->id);
    *e = now;
    eng->opt->stats.name_swaps += 1u;
}

// What tag ID, which isn't declared where the names are, stands for later, or 0. A struct's body and a prototype are kept as tokens and
// parsed when something needs them, and `struct B* next;` in one of them declared the B that has its body later.
BUSTER_WF_COLD
static uint32_t wf_opt_later_tag_cold(WfEngine* eng, uint32_t id)
{
    uint32_t tag = 0u;
    if (wf_opt_changes_later(eng, id))
    {
        tag = eng->opt->store.name_log[eng->opt->ident_meta[id].latest_name_log - 1u].tag;
        tag = wf_tag_struct_sid_value(tag) != 0u ? tag : 0u;
        eng->tag_struct_id[id] = tag;
    }
    return tag;
}

// Gives identifier ID the meaning that it has at name_mark, and no other one. It has few entries, which are exchanged from name_at on.
BUSTER_WF_COLD
static void wf_opt_own_name_cold(WfEngine* eng, uint32_t id)
{
    WfOptUnitStore* const s = &eng->opt->store;
    const bool back = s->name_mark < s->name_at;
    const uint32_t first = back ? s->name_mark : s->name_at;
    const uint32_t last = back ? s->name_at : s->name_mark;
    uint32_t next;
    do
    {
        next = 0u;
        for (uint32_t e = eng->opt->ident_meta[id].latest_name_log; e > first; e = s->name_log[e - 1u].before)
        {
            next = e <= last && s->name_log[e - 1u].under == 0u && (next == 0u || !back) ? e : next;
        }
        if (next != 0u)
        {
            WfOptNameLog* const e = &s->name_log[next - 1u];
            wf_opt_swap_name_cold(eng, e);
            e->under = s->name_own != 0u ? s->name_own : BUSTER_WF_OPT_NAMES_END;
            s->name_own = next;
        }
    } while (next != 0u);
}

// The same for the identifiers among the N tokens at KINDS and DATAS, if the tables aren't at name_mark. The function's own have it already,
// and these are of a struct's body or a prototype that something in it needs.
static void wf_opt_own_names(WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t n)
{
    const WfOptUnitStore* const s = &eng->opt->store;
    const uint32_t first = s->name_mark < s->name_at ? s->name_mark : s->name_at;
    const __m128i ident = _mm_set1_epi8((char)WF_TOK_IDENT);
    for (uint32_t i = 0u; i < n && s->name_mark != s->name_at; i += 16u)
    {
        const __mmask16 live = (__mmask16)_bzhi_u32(0xffffu, n - i < 16u ? n - i : 16u);
        const __mmask16 m = _mm_mask_cmpeq_epi8_mask(live, _mm_maskz_loadu_epi8(live, kinds + i), ident);
        const __m512i id = _mm512_maskz_loadu_epi32(live, datas + i);
        const __m512i latest = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), m, id, &eng->opt->ident_meta[0].latest_name_log, 8);
        for (uint32_t later = _mm512_mask_cmpgt_epu32_mask(m, latest, _mm512_set1_epi32((int)first)); later != 0u; later &= later - 1u)
        {
            wf_opt_own_name_cold(eng, datas[i + _tzcnt_u32(later)]);
        }
    }
}
_Static_assert(sizeof(WfOptIdentMeta) == 8u, "wf_opt_own_names scales an identifier by the size of its WfOptIdentMeta");

BUSTER_WF_COLD
static void wf_opt_set_names_cold(WfEngine* eng, uint32_t fi)
{
    WfOptUnitStore* const s = &eng->opt->store;
    while (s->name_own != 0u)
    {
        WfOptNameLog* const e = &s->name_log[s->name_own - 1u];
        wf_opt_swap_name_cold(eng, e);
        s->name_own = e->under != BUSTER_WF_OPT_NAMES_END ? e->under : 0u;
        e->under = 0u;
    }
    const WfOptFnDesc* const fn = fi != BUSTER_WF_OPT_NAMES_END ? &s->fns[fi] : NULL;
    s->name_fn = fi;
    s->name_mark = fn != NULL ? fn->name_mark : s->name_count;
    const uint32_t distance = s->name_mark > s->name_at ? s->name_mark - s->name_at : s->name_at - s->name_mark;
    if (fn != NULL && distance > fn->tok_count / BUSTER_WF_OPT_NAME_TOKENS)
    {
        wf_opt_own_name_cold(eng, fn->name_id);
        wf_opt_own_names(eng, s->tok_kind + fn->tok_off, s->tok_data + fn->data_off, fn->tok_count);
        if ((fn->flags & BUSTER_WF_OPT_FN_PARAMS_LAZY) != 0u)
        {
            wf_opt_own_names(eng, eng->lazy_tok_k + fn->param_off, eng->lazy_tok_d + fn->param_off, fn->nparams);
        }
        uint32_t entry_list;
        const uint32_t entry_tokens = wf_opt_entry_list(eng, fn, &entry_list);
        if (BUSTER_UNLIKELY(entry_tokens != 0u))
        {
            wf_opt_own_names(eng, eng->lazy_tok_k + entry_list, eng->lazy_tok_d + entry_list, entry_tokens);
        }
    }
    else
    {
        while (s->name_at > s->name_mark)
        {
            s->name_at -= 1u;
            wf_opt_swap_name_cold(eng, &s->name_log[s->name_at]);
        }
        while (s->name_at < s->name_mark)
        {
            wf_opt_swap_name_cold(eng, &s->name_log[s->name_at]);
            s->name_at += 1u;
        }
    }
}

// Gives what function FI of the store names the meaning that it has where FI is defined, or for BUSTER_WF_OPT_NAMES_END every name the one at
// the end of the file. Returns the function that the tables were for. If many entries lie between, only the ones of the names in FI's
// tokens are exchanged, so that a function that goes into a distant caller costs no more than its own length. No block's names may be bound
// (wf_opt_names_in_body).
static uint32_t wf_opt_names_for(WfEngine* eng, uint32_t fi)
{
    WfOptUnitStore* const s = eng->opt != NULL ? &eng->opt->store : NULL;
    const uint32_t was = s != NULL ? s->name_fn : BUSTER_WF_OPT_NAMES_END;
    if (fi != was && s != NULL)
    {
        const uint32_t mark = fi != BUSTER_WF_OPT_NAMES_END ? s->fns[fi].name_mark : s->name_count;
        if (BUSTER_LIKELY(mark == s->name_at && s->name_own == 0u))
        {
            s->name_fn = fi;
            s->name_mark = mark;
        }
        else
        {
            wf_opt_set_names_cold(eng, fi);
        }
    }
    return was;
}

// The same inside a function's body.
BUSTER_WF_COLD
static uint32_t wf_opt_names_in_body(WfEngine* eng, uint32_t fi)
{
    const WfHiddenScopes hidden = wf_hide_scopes(eng);
    // Without room for the scopes' names the tables stay those of the function that they are for.
    const uint32_t was = wf_opt_names_for(eng, hidden.rows.no_room && eng->opt != NULL ? eng->opt->store.name_fn : fi);
    wf_show_scopes(eng, hidden);
    return was;
}

// What a stored body holds that has to be looked at when it is stored.
#define BUSTER_WF_OPT_BODY_PRAGMA UINT32_C(1)
#define BUSTER_WF_OPT_BODY_ATTRIBUTE UINT32_C(2)
#define BUSTER_WF_OPT_BODY_SPMD UINT32_C(8)
#define BUSTER_WF_OPT_BODY_ASM UINT32_C(4)

// Copies the N tokens of a body at KINDS and DATAS into the store at TOFF and DOFF, where BUSTER_WF_TILE_PAD more may be read and written.
// Says which of BUSTER_WF_OPT_BODY_* are among them, and gives name_top the highest identifier.
static uint32_t wf_opt_store_tokens(WfOptUnitStore* s, uint32_t toff, uint32_t doff, const uint8_t* kinds, const uint32_t* datas, uint32_t n)
{
    const __m512i ident = _mm512_set1_epi8((char)WF_TOK_IDENT);
    const __m512i pragma = _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK);
    const __m512i attribute = _mm512_set1_epi8((char)WF_TOK_KW_ATTRIBUTE);
    const __m512i kw_asm = _mm512_set1_epi8((char)WF_TOK_KW_ASM);
    uint8_t* const to_kinds = s->tok_kind + toff;
    uint32_t* const to_datas = s->tok_data + doff;
    __m512i top = _mm512_setzero_si512();
    __mmask64 pragmas = 0u;
    __mmask64 attributes = 0u;
    __mmask16 loops = 0u;
    const __m512i foreach_id = _mm512_set1_epi32((int)s->foreach_id);
    __mmask64 asms = 0u;
    for (uint32_t i = 0u; i < n; i += 64u)
    {
        const __mmask64 live = _bzhi_u64(UINT64_MAX, n - i < 64u ? n - i : 64u);
        const __m512i k = _mm512_loadu_si512((const void*)(kinds + i));
        const uint64_t idents = _mm512_mask_cmpeq_epi8_mask(live, k, ident);
        pragmas |= _mm512_mask_cmpeq_epi8_mask(live, k, pragma);
        attributes |= _mm512_mask_cmpeq_epi8_mask(live, k, attribute);
        asms |= _mm512_mask_cmpeq_epi8_mask(live, k, kw_asm);
        _mm512_storeu_si512((void*)(to_kinds + i), k);
        for (uint32_t j = 0u; j < 64u; j += 16u)
        {
            const __m512i data = _mm512_loadu_si512((const void*)(datas + i + j));
            _mm512_storeu_si512((void*)(to_datas + i + j), data);
            top = _mm512_mask_max_epu32(top, (__mmask16)(idents >> j), top, data);
            loops |= _mm512_mask_cmpeq_epi32_mask((__mmask16)(idents >> j), data, foreach_id);
        }
    }
    s->name_top = _mm512_reduce_max_epu32(top);
    return (pragmas != 0u ? BUSTER_WF_OPT_BODY_PRAGMA : 0u) | (attributes != 0u ? BUSTER_WF_OPT_BODY_ATTRIBUTE : 0u) |
           (loops != 0u ? BUSTER_WF_OPT_BODY_SPMD : 0u) |
           (asms != 0u ? BUSTER_WF_OPT_BODY_ASM : 0u);
}

// The highest identifier among the N tokens at KINDS and DATAS, which may be read a vector further.
static uint32_t wf_opt_highest_name(const uint8_t* kinds, const uint32_t* datas, uint32_t n)
{
    const __m128i ident = _mm_set1_epi8((char)WF_TOK_IDENT);
    __m512i top = _mm512_setzero_si512();
    for (uint32_t i = 0u; i < n; i += 16u)
    {
        const __mmask16 live = (__mmask16)_bzhi_u32(0xffffu, n - i < 16u ? n - i : 16u);
        const __mmask16 m = _mm_mask_cmpeq_epi8_mask(live, _mm_loadu_si128((const __m128i*)(const void*)(kinds + i)), ident);
        top = _mm512_mask_max_epu32(top, m, top, _mm512_loadu_si512((const void*)(datas + i)));
    }
    return _mm512_reduce_max_epu32(top);
}

// The last function in the store stands where the names are now, after its own is bound.
static void wf_opt_store_names(WfEngine* eng)
{
    WfOptUnitStore* const s = &eng->opt->store;
    s->name_max = s->name_top > s->name_max ? s->name_top : s->name_max;
    s->name_sid = eng->struct_count;
    s->name_stored = s->name_count;
    s->fns[s->fn_count - 1u].name_mark = s->name_count;
}

// ---------------------------------------------------------------------------
// 5. A function's capture
// ---------------------------------------------------------------------------

// Transfer captured function descriptors and identifier metadata from old_id to new_id when an unmarked function
// is promoted into an overload set (#6927). Returns true if any captured function belonged to old_id.
BUSTER_WF_COLD
static bool wf_opt_rename_fn_cold(WfEngine* eng, uint32_t old_id, uint32_t new_id)
{
    bool moved = false;
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL)
    {
        WfOptUnitStore* const s = &opt->store;
        for (uint32_t i = 0u; i < s->fn_count; i += 1u)
        {
            if (s->fns[i].name_id == old_id)
            {
                s->fns[i].name_id = new_id;
                moved = true;
            }
        }
        if (old_id < opt->ident_meta_cap && new_id < opt->ident_meta_cap)
        {
            wf_opt_touch_ident(opt, new_id);
            opt->ident_meta[new_id] = opt->ident_meta[old_id];
            opt->ident_meta[old_id] = (WfOptIdentMeta){ 0 };
        }
    }
    return moved;
}

// Grow WfOptUnitStore packed token arena (preserving alignment & zero guards, generalizing #5304).
BUSTER_WF_COLD
static bool wf_opt_grow_tok_store_cold(WfOptUnitStore* s, uint64_t need_toks)
{
    bool ok = false;
    uint64_t ncap = (uint64_t)s->tok_cap;
    while (ncap < need_toks && ncap < (UINT64_C(1) << 27))
    {
        ncap *= 2u;
    }
    if (ncap >= need_toks && ncap <= (UINT64_C(1) << 27))
    {
        const size_t nbytes = (size_t)(ncap * 5u);
        void* const nmem = mmap(NULL, nbytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (nmem != MAP_FAILED)
        {
            (void)madvise(nmem, nbytes, s->tok_huge ? MADV_HUGEPAGE : MADV_NOHUGEPAGE);
            uint32_t* const nd = (uint32_t*)nmem;
            uint8_t* const nk = (uint8_t*)nmem + (size_t)(ncap * 4u);
            if (s->tok_data_used > 0u)
            {
                memcpy(nd, s->tok_data, (size_t)s->tok_data_used * sizeof(uint32_t));
            }
            if (s->tok_kind_used > 0u)
            {
                memcpy(nk, s->tok_kind, (size_t)s->tok_kind_used);
            }
            if (s->tok_owned)
            {
                (void)munmap(s->tok_data, (size_t)s->tok_cap * 5u);
            }
            s->tok_data = nd;
            s->tok_kind = nk;
            s->tok_cap = (uint32_t)ncap;
            s->tok_owned = true;
            ok = true;
        }
    }
    return ok;
}

// The body at BODY_START, COUNT tokens whose copy at DATAS is captured, has a pragma (#6124). Each takes effect here, in its place in
// the file: a pack, visibility or weak one as wf_take_body_pragmas_cold has it, and a floating-point one for this whole function
// alone, where it can only take a permission away.
BUSTER_WF_COLD
static void wf_opt_capture_pragmas_cold(WfEngine* eng, uint32_t* datas, uint32_t body_start, uint32_t count, uint8_t* fp_contract, uint8_t* fenv_access)
{
    const uint8_t* const kinds = eng->tile->kind + body_start;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        if (kinds[i] == WF_TOK_PRAGMA_PACK)
        {
            const uint32_t code = datas[i];
            const bool stdc = (code & (BUSTER_WF_PRAGMA_VIS_BIT | BUSTER_WF_PRAGMA_WEAK_BIT)) == 0u && (code & BUSTER_WF_PRAGMA_OPT_STDC_BIT) != 0u;
            const uint32_t which = code & 3u;
            const uint32_t val = (code >> 2) & 3u;
            if (stdc && which == BUSTER_WF_OPT_STDC_FENV_ACCESS && val == BUSTER_WF_OPT_STDC_VAL_ON)
            {
                *fenv_access = 1u;
            }
            else if (stdc && which == BUSTER_WF_OPT_STDC_FP_CONTRACT && val == BUSTER_WF_OPT_STDC_VAL_OFF)
            {
                *fp_contract = WF_OPT_FP_CONTRACT_OFF;
            }
        }
    }
    wf_take_body_pragmas_cold(eng, datas, body_start, count, fenv_access);
}

// Whether one of a body's names is `weak`, as in `extern int x __attribute__((weak));`. The body has an attribute.
BUSTER_WF_COLD
static bool wf_opt_body_names_weak_cold(const WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t count)
{
    bool found = false;
    for (uint32_t i = 0u; i < count && !found; i += 1u)
    {
        const uint32_t id = kinds[i] == WF_TOK_IDENT ? datas[i] : 0u;
        const uint32_t len = id != 0u ? eng->ident_str_len[id] : 0u;
        const char* const name = (const char*)wf_ident_ptr(eng, id);
        found = (len == 4u && memcmp(name, "weak", 4u) == 0) || (len == 8u && memcmp(name, "__weak__", 8u) == 0);
    }
    return found;
}

#include <buster/compiler/opt/spmd.c>

// Whether a body may contain a block-scope declaration with linkage and an asm label (excluding register locals like
// `register long r10 __asm__("r10")` and inline asm statements) (#6659).
BUSTER_WF_COLD
static bool wf_opt_body_has_asm_label_cold(const uint8_t* kinds, uint32_t count)
{
    bool found = false;
    for (uint32_t i = 1u; i < count && !found; i += 1u)
    {
        if (kinds[i] == WF_TOK_KW_ASM)
        {
            const uint8_t prev = kinds[i - 1u];
            if (prev == WF_TOK_IDENT || prev == WF_TOK_RPAREN || prev == WF_TOK_RBRACKET)
            {
                bool has_extern = false;
                bool has_register = false;
                bool has_ctrl = false;
                uint32_t j = i;
                while (j > 0u)
                {
                    j -= 1u;
                    const uint8_t k = kinds[j];
                    if (k == WF_TOK_SEMI || k == WF_TOK_LBRACE || k == WF_TOK_RBRACE)
                    {
                        break;
                    }
                    has_extern = has_extern || k == WF_TOK_KW_EXTERN;
                    has_register = has_register || k == WF_TOK_KW_REGISTER;
                    has_ctrl = has_ctrl || k == WF_TOK_KW_IF || k == WF_TOK_KW_WHILE || k == WF_TOK_KW_FOR || k == WF_TOK_KW_SWITCH;
                }
                found = !has_register && !has_ctrl && (has_extern || prev == WF_TOK_RPAREN);
            }
        }
    }
    return found;
}

// Capture a defined function persistently into WfOptUnitStore (Opt-1.2).
// Copies packed 5 B/tok body (64B-aligned with zero tail sentinel for in-place AVX-512 replay),
// source-line spans, the words of its parameters and its result, definition-time pragma/FP state, and the place of its names in the log.
static bool wf_opt_capture_fn_cold(
    WfEngine* eng, uint32_t name_id, uint32_t wf_ret_ty, uint32_t wf_fn_flags,
    const uint32_t* pids, const uint32_t* ptys, uint32_t nparams, bool is_variadic,
    bool is_weak, uint32_t decl_flags, bool keep_fn, uint32_t body_start, uint32_t body_end,
    bool is_deferred_inline, bool params_lazy, uint32_t lazy_param_off, uint32_t lazy_param_len,
    bool c99_inline_only, bool kr_definition, WfParamMask kr_promoted_mask)
{
    bool ok = false;
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->capture_active && body_end > body_start)
    {
        WfOptUnitStore* const s = &opt->store;
        const WfTile* const tile = eng->tile;
        const uint32_t tok_count = (body_end - body_start) + 1u;
        const uint64_t need_k = (uint64_t)((s->tok_kind_used + 63u) & ~63u) + tok_count + BUSTER_WF_TILE_PAD;
        const uint64_t need_d = (uint64_t)((s->tok_data_used + 15u) & ~15u) + tok_count + BUSTER_WF_TILE_PAD;
        const uint64_t need_t = need_k > need_d ? need_k : need_d;

        if (BUSTER_UNLIKELY(need_t > s->tok_cap))
        {
            (void)wf_opt_grow_tok_store_cold(s, need_t);
        }
        if (s->fn_count < s->fn_cap && need_t <= s->tok_cap && s->param_used + nparams <= s->param_cap)
        {
            // 1. By this declaration or one before.
            s->always_inline = s->always_inline || (wf_decl_always_inline_bit(eng) | (eng->binds[name_id] & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT)) != 0u;

            // 2. Pack body tokens 64B-aligned with zero tail guard (#5304 layout).
            const uint32_t toff = (s->tok_kind_used + 63u) & ~63u;
            const uint32_t doff = (s->tok_data_used + 15u) & ~15u;
            const uint32_t holds = wf_opt_store_tokens(s, toff, doff, tile->kind + body_start, tile->data + body_start, tok_count);
            memset(s->tok_kind + toff + tok_count, 0, 4u);
            s->tok_kind_used = toff + tok_count + 4u;
            s->tok_longest = tok_count > s->tok_longest ? tok_count : s->tok_longest;
            memset(s->tok_data + doff + tok_count, 0, 16u);
            s->tok_data_used = doff + tok_count + 4u;
            const uint8_t body_pack = eng->pragma_pack;
            const uint8_t body_vis = eng->pragma_visibility;
            uint8_t fp_contract = opt->cur_fp_contract;
            uint8_t fenv_access = opt->cur_fenv_access;
            if (BUSTER_UNLIKELY((holds & BUSTER_WF_OPT_BODY_ATTRIBUTE) != 0u))
            {
                s->weak_in_body = s->weak_in_body || wf_opt_body_names_weak_cold(eng, s->tok_kind + toff, s->tok_data + doff, tok_count);
            }
            if (BUSTER_UNLIKELY((holds & BUSTER_WF_OPT_BODY_ASM) != 0u))
            {
                s->asm_in_body = s->asm_in_body || wf_opt_body_has_asm_label_cold(s->tok_kind + toff, tok_count);
            }
            if (BUSTER_UNLIKELY((holds & BUSTER_WF_OPT_BODY_PRAGMA) != 0u))
            {
                wf_opt_capture_pragmas_cold(eng, s->tok_data + doff, body_start, tok_count, &fp_contract, &fenv_access);
            }

            // 3. Capture compact RLE source-line spans overlapping [body_start .. body_end].
            const uint32_t ls_off = s->line_span_used;
            uint32_t ls_cnt = 0u;
            if (BUSTER_UNLIKELY(tile->dyn_line_count > 0u))
            {
                // They are in the order of their tokens, and the tile may have one for each token: find the body's first.
                uint32_t di = 0u;
                uint32_t di_end = tile->dyn_line_count;
                while (di < di_end)
                {
                    const uint32_t mid = di + (di_end - di) / 2u;
                    const bool before = tile->dyn_line_idx[mid] < body_start;
                    di = before ? mid + 1u : di;
                    di_end = before ? di_end : mid;
                }
                for (; di < tile->dyn_line_count && tile->dyn_line_idx[di] <= body_end && s->line_span_used < s->line_span_cap; di += 1u)
                {
                    s->line_spans[s->line_span_used++] = (WfOptLineSpan){
                        .rel_tok = tile->dyn_line_idx[di] - body_start,
                        .src_off = tile->dyn_line_off[di],
                    };
                    ls_cnt += 1u;
                }
                if (di < tile->dyn_line_count && tile->dyn_line_idx[di] <= body_end)
                {
                    wf_fail_cold(eng, "too many places in one unit whose line is needed");
                }
            }

            // 4. Capture parameter symbol IDs with the codes of their types, and the types' words.
            uint32_t poff = s->param_used;
            uint32_t stored_nparams = nparams;
            if (params_lazy)
            {
                poff = lazy_param_off;
                stored_nparams = lazy_param_len;
            }
            else if (nparams > 0u)
            {
                for (uint32_t pi = 0u; pi < nparams; pi += 1u)
                {
                    s->param_ids[poff + pi] = pids != NULL ? pids[pi] : 0u;
                    s->param_wf_tys[poff + pi] = ptys != NULL ? ptys[pi] : wf_ty_scalar(2u, false);
                }
                s->param_used = poff + nparams;
            }

            // 5. Append persistent WfOptFnDesc.
            const uint32_t fn_idx = s->fn_count++;
            uint16_t flags = 0u;
            if (is_variadic)
            {
                flags |= BUSTER_WF_OPT_FN_VARIADIC;
            }
            if (is_weak)
            {
                flags |= BUSTER_WF_OPT_FN_WEAK;
            }
            if ((decl_flags & 1u) != 0u)
            {
                flags |= BUSTER_WF_OPT_FN_STATIC;
            }
            if ((decl_flags & 4u) != 0u)
            {
                flags |= BUSTER_WF_OPT_FN_INLINE;
            }
            if (keep_fn)
            {
                flags |= BUSTER_WF_OPT_FN_USED | BUSTER_WF_OPT_FN_KEEP;
            }
            if (is_deferred_inline)
            {
                flags |= BUSTER_WF_OPT_FN_DEFERRED_INLINE;
            }
            if (params_lazy)
            {
                flags |= BUSTER_WF_OPT_FN_PARAMS_LAZY;
            }
            if (c99_inline_only)
            {
                flags |= BUSTER_WF_OPT_FN_C99_INLINE;
            }
            if (kr_definition)
            {
                flags |= BUSTER_WF_OPT_FN_OLD_STYLE;
            }
            if (eng->decl_is_gnu_inline)
            {
                flags |= BUSTER_WF_OPT_FN_GNU_INLINE;
            }
            if (wf_opt_fn_in_bisect(&opt->cfg, fn_idx))
            {
                flags |= BUSTER_WF_OPT_FN_OPT_ELIGIBLE;
            }

            s->fns[fn_idx] = (WfOptFnDesc){
                .name_id = name_id,
                .fn_index = fn_idx,
                .tok_off = toff,
                .data_off = doff,
                .tok_count = tok_count,
                .line_span_off = ls_off,
                .line_span_count = ls_cnt,
                .param_off = poff,
                .nparams = stored_nparams,
                .wf_ret_ty = wf_ret_ty,
                .wf_fn_flags = wf_fn_flags | (eng->diag_decl_extension ? BUSTER_WF_FN_EXTENSION_BIT : 0u),
                .name_mark = s->name_count,
                .fallback_ref_off = 0u,
                .fallback_ref_count = 0u,
                .flags = flags,
                .pragma_pack = body_pack,
                .pragma_visibility = body_vis,
                .fp_contract = fp_contract,
                .fenv_access = fenv_access,
                .spmd_calls = 0u,
                .pad0 = { 0u, 0u },
                .kr_promoted_mask = kr_promoted_mask,
                .ov_limit = wf_ov_capture_limit(eng),
            };

            if ((holds & BUSTER_WF_OPT_BODY_SPMD) != 0u)
            {
                wf_spmd_capture(eng, &s->fns[fn_idx], body_start);
            }
            opt->stats.captured_fns += 1u;
            if (is_deferred_inline)
            {
                opt->stats.captured_deferred_fns += 1u;
            }
            opt->stats.captured_body_toks += tok_count;
            opt->stats.captured_params += params_lazy ? 0u : nparams;
            opt->stats.captured_line_spans += ls_cnt;
            if (eng->ident_count != s->name_seen[0])
            {
                s->name_floor = s->name_seen[1];
                s->name_seen[1] = s->name_seen[0];
                s->name_seen[0] = eng->ident_count;
            }
            if (params_lazy)
            {
                const uint32_t highest = wf_opt_highest_name(eng->lazy_tok_k + poff, eng->lazy_tok_d + poff, stored_nparams);
                s->name_top = highest > s->name_top ? highest : s->name_top;
            }
            s->name_most = s->name_top > s->name_most ? s->name_top : s->name_most;
            ok = true;
        }
        else
        {
            wf_fail_cold(eng, s->fn_count >= s->fn_cap                 ? "more than 131072 functions in one unit"
                              : s->param_used + nparams > s->param_cap ? "the functions of one unit have more than 262144 parameters"
                                                                       : "the functions of one unit have more than 134217728 tokens");
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 8. Unit Finalization: Fallback Compatibility Contract & In-Place Replay (Opt-1.2/1.4)
// ---------------------------------------------------------------------------

// Record deduplicated referenced symbols from relocs[r0..r1), data_relocs[dr0..dr1) and .tdata's [tr0..tr1) for a fallback function
// in O(N) via a generation stamp, so M3 dead-internal elimination retains every internal function referenced.
static void wf_opt_record_fallback_refs(WfEngine* eng, WfOptFnDesc* fn, uint32_t r0, uint32_t r1, uint32_t dr0, uint32_t dr1,
                                        uint32_t tr0, uint32_t tr1)
{
    WfOptCtx* const opt = eng->opt;
    WfOptUnitStore* const s = &opt->store;
    const uint32_t off = s->fallback_ref_used;
    uint32_t cnt = 0u;
    if (r0 < r1 || dr0 < dr1 || tr0 < tr1)
    {
        opt->sym_seen_cur += 1u;
        if (BUSTER_UNLIKELY(opt->sym_seen_cur == 0u))
        {
            memset(opt->sym_seen_gen, 0, (size_t)opt->sym_seen_cap * sizeof(uint32_t));
            opt->sym_seen_cur = 1u;
        }
        const uint32_t gen = opt->sym_seen_cur;
        uint32_t* const sgen = opt->sym_seen_gen;
        const uint32_t scap = opt->sym_seen_cap;
        for (uint32_t ri = r0; ri < r1; ri += 1u)
        {
            const uint32_t sym = eng->relocs[ri].sym_idx;
            if (sym != 0u && sym < scap && sgen[sym] != gen && off + cnt < s->fallback_ref_cap)
            {
                sgen[sym] = gen;
                s->fallback_refs[off + cnt] = sym;
                cnt += 1u;
            }
        }
        for (uint32_t di = dr0; di < dr1; di += 1u)
        {
            const uint32_t sym = eng->data_relocs[di].sym_idx;
            if (sym != 0u && sym < scap && sgen[sym] != gen && off + cnt < s->fallback_ref_cap)
            {
                sgen[sym] = gen;
                s->fallback_refs[off + cnt] = sym;
                cnt += 1u;
            }
        }
        for (uint32_t ti = tr0; ti < tr1; ti += 1u)
        {
            const uint32_t sym = eng->init_other.relocs[ti].sym_idx;
            if (sym != 0u && sym < scap && sgen[sym] != gen && off + cnt < s->fallback_ref_cap)
            {
                sgen[sym] = gen;
                s->fallback_refs[off + cnt] = sym;
                cnt += 1u;
            }
        }
    }
    s->fallback_ref_used = off + cnt;
    fn->fallback_ref_off = off;
    fn->fallback_ref_count = cnt;
    opt->stats.fallback_refs_total += cnt;
}

// -O0's lowering of FN, which the capture store holds, to the end of the object.
static void wf_opt_lower_base_cold(WfEngine* eng, const WfOptFnDesc* fn, uint8_t* own_kind, uint32_t* own_data)
{
    WfOptCtx* const opt = eng->opt;
    eng->stmt_p = UINT32_MAX; // these tokens have no statement yet that a call without a return could end
    WfOptUnitStore* const s = &opt->store;
    WfTile* const tile = eng->tile;
    const WfLinkedReading reading = wf_linked_begin(eng, fn->name_id);
    uint32_t fn_flags = fn->wf_fn_flags;
    const bool saved_fn_ext = eng->diag_fn_extension;
    const bool saved_decl_ext = eng->diag_decl_extension;
    eng->diag_fn_extension = (fn->wf_fn_flags & BUSTER_WF_FN_EXTENSION_BIT) != 0u;
    eng->diag_decl_extension = false;
    if ((fn->flags & BUSTER_WF_OPT_FN_PARAMS_LAZY) != 0u)
    {
        const uint32_t plen = fn->nparams;
        const uint32_t bpos = 2u + plen;
        tile->kind = own_kind;
        tile->data = own_data;
        own_kind[0] = WF_TOK_LPAREN;
        own_data[0] = 0u;
        memcpy(own_kind + 1u, eng->lazy_tok_k + fn->param_off, plen);
        memcpy(own_data + 1u, eng->lazy_tok_d + fn->param_off, (size_t)plen * sizeof(uint32_t));
        own_kind[1u + plen] = WF_TOK_RPAREN;
        own_data[1u + plen] = 0u;
        memset(own_kind + bpos, 0, BUSTER_WF_TILE_PAD);
        tile->count = bpos;
        eng->carry_brace = 0u;
        eng->carry_paren = 0u;
        wf_structure_tile(eng);
        WfFnParamRes pr = {
            .dst_pids = eng->param_ids_ext,
            .dst_ptys = eng->param_types_ext,
            .may_be_names = true,
        };
        wf_read_kept_list_cold(eng, fn->name_id, 1u, bpos, fn->wf_ret_ty, &pr);
        if (eng->fn_proto_idx[fn->name_id] != 0u)
        {
            const WfBind pb = eng->binds[fn->name_id];
            const bool pb_is_fn = (wf_bind_sym_kind(pb) == WF_SYM_FUNC);
            const uint64_t pb_linkage = pb_is_fn ? (pb & BUSTER_WF_FUNC_LINKAGE_MASK) : 0u;
            wf_set_fn_proto_idx(eng, fn->name_id, 0u);
            if (BUSTER_UNLIKELY(pr.has_special || pr.record_sig || pr.is_variadic))
            {
                wf_bind_func_sig_cold(eng, fn->name_id, fn->wf_ret_ty, eng->param_types_ext, eng->param_ids_ext, pr.nparams,
                                      pr.is_variadic, pb_linkage);
            }
            else if (pr.nparams != 0u || (pb_is_fn && wf_bind_fn_sig(pb) != 0u))
            {
                if (BUSTER_UNLIKELY(!wf_bind_func_plain_fast_cold(eng, fn->name_id, fn->wf_ret_ty, eng->param_types_ext,
                                                                  eng->param_ids_ext, pr.nparams, pr.p64_mask, pb_linkage)))
                {
                    wf_bind_func_plain_slow_cold(eng, fn->name_id, fn->wf_ret_ty, eng->param_types_ext, eng->param_ids_ext,
                                                 pr.nparams, pr.p64_mask, pb_linkage);
                }
            }
            else
            {
                wf_set_bind(eng, fn->name_id, wf_bind_func(fn->wf_ret_ty, 0u, false, pr.p64_mask) | pb_linkage);
            }
        }
        fn_flags = (pr.nparams << 2) | (pr.has_special ? 2u : 0u) |
                   ((fn->flags & BUSTER_WF_OPT_FN_C99_INLINE) != 0u ? 0u : 1u);
        fn_flags |= BUSTER_UNLIKELY(pr.computes) ? wf_vm_list_cold(eng, 1u) : 0u;
        eng->cur_param_ids = eng->param_ids_ext;
        eng->cur_param_types = eng->param_types_ext;
        eng->fn_is_variadic = pr.is_variadic;
    }
    else
    {
        eng->cur_param_ids = s->param_ids + fn->param_off;
        eng->cur_param_types = s->param_wf_tys + fn->param_off;
        eng->fn_is_variadic = (fn->flags & BUSTER_WF_OPT_FN_VARIADIC) != 0u;
    }

    // Zero-copy in-place lowering directly out of WfOptUnitStore's 64B-aligned packed arena!
    tile->kind = s->tok_kind + fn->tok_off;
    tile->data = s->tok_data + fn->data_off;
    tile->count = fn->tok_count;
    tile->dyn_line_count = 0u;
    for (uint32_t li = 0u; li < fn->line_span_count; li += 1u)
    {
        const WfOptLineSpan sp = s->line_spans[fn->line_span_off + li];
        tile->dyn_line_idx[li] = sp.rel_tok;
        tile->dyn_line_off[li] = sp.src_off;
        tile->dyn_line_count = li + 1u;
    }
    eng->carry_brace = 0u;
    eng->carry_paren = 0u;
    wf_structure_tile(eng);

    if (BUSTER_UNLIKELY(eng->fn_align_count != 0u))
    {
        wf_place_aligned_fn_cold(eng, fn->name_id);
    }
    const uint8_t saved_pack = eng->pragma_pack;
    const uint8_t saved_fenv = eng->pragma_fenv_access;
    const uint8_t saved_vis = eng->pragma_visibility;
    eng->pragma_pack = fn->pragma_pack;
    eng->pragma_fenv_access = fn->fenv_access;
    eng->pragma_visibility = fn->pragma_visibility;
    eng->decl_is_weak = (fn->flags & BUSTER_WF_OPT_FN_WEAK) != 0u;
    opt->emitting_fallback = true;
    eng->cur_param_kr_promoted_mask = fn->kr_promoted_mask;
    const uint32_t saved_ov_lim = eng->ov_visible_limit;
    eng->ov_visible_limit = fn->ov_limit;
    wf_lower_function(eng, fn->name_id, fn->wf_ret_ty, fn_flags, 0u, fn->tok_count - 1u, true);
    eng->ov_visible_limit = saved_ov_lim;
    eng->cur_param_kr_promoted_mask = (WfParamMask){ 0 };
    opt->emitting_fallback = false;
    if (eng->mop_count != 0u || eng->fn_fixup_count != 0u || eng->patch_count != 0u)
    {
        wf_flush_and_patch_tile(eng);
    }
    eng->pragma_pack = saved_pack;
    eng->pragma_fenv_access = saved_fenv;
    eng->pragma_visibility = saved_vis;
    eng->fn_is_variadic = false;
    eng->decl_is_weak = false;
    eng->diag_fn_extension = saved_fn_ext;
    eng->diag_decl_extension = saved_decl_ext;
    tile->dyn_line_count = 0u;
    wf_linked_end(eng, &reading, true);
}

// Compiles FN with the optimizing path where it can, and else with -O0's lowering, or fails when that may not be used.
static void wf_opt_lower_captured_fallback_fn(WfEngine* eng, WfOptFnDesc* fn, uint8_t* own_kind, uint32_t* own_data)
{
    WfOptCtx* const opt = eng->opt;
    (void)wf_opt_names_for(eng, fn->fn_index);
    const bool strict = opt->cfg.opt_strict && ((fn->flags & BUSTER_WF_OPT_FN_OPT_ELIGIBLE) != 0u);
    const char* incompat_reason = NULL;
    const bool compat = wf_opt_check_lowering_compat(&opt->cfg, true, &incompat_reason);
    // Finishing the function binds its name without it. Later callers are still to take its body.
    const WfBind always = eng->binds[fn->name_id] & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT;
    bool optimized = false;
#if BUSTER_WF_OPT_CODEGEN
    const char* why = NULL;
    // K-Gang can contract across expressions in fast mode. It must still
    // honor every other flag check, and may never use serial code in that mode.
    const bool vector = fn->spmd != NULL && (compat || wf_opt_check_lowering_compat(&opt->cfg, false, NULL));
    optimized = ((compat && (fn->flags & BUSTER_WF_OPT_FN_OPT_ELIGIBLE) != 0u) || vector) &&
                wf_opt_codegen_try(&wf_opt_cg, eng, fn, own_kind, own_data, &why);
    if (!optimized && fn->spmd != NULL && !eng->failed)
    {
        for (const WfSpmdLoop* loop = fn->spmd; loop != NULL && !eng->failed; loop = loop->next)
        {
            if (!compat)
            {
                wf_spmd_error(eng, loop, 0u, incompat_reason);
            }
            else if (loop->strict || loop->width != 0u || opt->cfg.opt_strict || !loop->checked)
            {
                wf_spmd_error(eng, loop, loop->strict ? loop->access : 0u, why != NULL ? why : "cannot lower the region");
            }
            else if (opt->cfg.opt_report || opt->cfg.spmd_report)
            {
                fprintf(stderr, "buster-opt: _Foreach at line %u: 1 lane (serial): %s\n", loop->line, why != NULL ? why : "no vector path");
            }
        }
    }
    if (!optimized && why != NULL && !eng->failed)
    {
        const char* const name = (const char*)wf_ident_ptr(eng, fn->name_id);
        const int length = (int)(eng->ident_str_len[fn->name_id] < 64u ? eng->ident_str_len[fn->name_id] : 64u);
        if (opt->cfg.opt_report && fn->spmd == NULL)
        {
            fprintf(stderr, "buster-opt: '%.*s' takes -O0's code: %s\n", length, name, why);
        }
        if (strict)
        {
            snprintf(opt->fallback_diag, sizeof(opt->fallback_diag), "--opt-strict: '%.*s' can't be optimized: %.80s", length, name, why);
        }
    }
#endif

    if (optimized)
    {
        if (opt->cfg.opt_report || opt->cfg.spmd_report)
        {
            for (const WfSpmdLoop* loop = fn->spmd; loop != NULL; loop = loop->next)
            {
                fprintf(stderr, "buster-opt: _Foreach at line %u: %u lanes\n", loop->line, loop->lanes);
            }
        }
        fn->flags |= BUSTER_WF_OPT_FN_EMITTED;
    }
    else if (eng->failed)
    {
        // The function has an error.
    }
    else if (strict)
    {
        wf_fail_cold(eng, opt->fallback_diag[0] != '\0' ? opt->fallback_diag
                                                        : "--opt-strict forbids -O0 fallback (no optimizing backend for function yet)");
    }
    else if (!compat)
    {
        wf_fail_cold(eng, incompat_reason != NULL ? incompat_reason : "active flags are incompatible with -O0 fallback");
    }
    else if (fn->tok_count > BUSTER_WF_TILE_MAX - 64u)
    {
        wf_fail_cold(eng, "captured function exceeds tile capacity");
    }
    else
    {
        fn->flags |= BUSTER_WF_OPT_FN_EMITTED | BUSTER_WF_OPT_FN_FELL_BACK_O0;
        opt->stats.fallback_fns += 1u;
#if BUSTER_WF_OPT_CODEGEN
        opt->stats.no_memory_fns += why != NULL && wf_opt_codegen_lacked_memory(&wf_opt_cg) ? 1u : 0u;
        if (opt->fell_back != NULL)
        {
            opt->fell_back((const char*)wf_ident_ptr(eng, fn->name_id), eng->ident_str_len[fn->name_id], why);
        }
#endif

        const uint32_t r0 = eng->reloc_count;
        const uint32_t dr0 = eng->data_reloc_count;
        const uint32_t tr0 = eng->init_other.reloc_count;
        wf_opt_lower_base_cold(eng, fn, own_kind, own_data);
        wf_opt_record_fallback_refs(eng, fn, r0, eng->reloc_count, dr0, eng->data_reloc_count, tr0,
                                    eng->init_other.reloc_count);
    }
    if (always != 0u && !eng->failed)
    {
        wf_set_bind(eng, fn->name_id, eng->binds[fn->name_id] | always);
    }
}

// wf_check_defined_once_cold's rule for the functions of the store, none of which has been compiled yet.
BUSTER_WF_COLD
static void wf_opt_check_defined_once_cold(WfEngine* eng)
{
    uint64_t seen[BUSTER_WF_MAX_IDENTS / 64u];
    memset(seen, 0, ((size_t)eng->ident_count / 64u + 1u) * sizeof(uint64_t));
    const WfOptUnitStore* const s = &eng->opt->store;
    for (uint32_t fi = 0u; fi < s->fn_count; fi += 1u)
    {
        const uint32_t id = s->fns[fi].name_id;
        const bool counts = (s->fns[fi].flags & BUSTER_WF_OPT_FN_GNU_INLINE) == 0u;
        if (counts && ((seen[id / 64u] >> (id % 64u)) & 1u) != 0u)
        {
            wf_refuse_again_cold(eng, id, BUSTER_WF_AGAIN_TWICE);
        }
        seen[id / 64u] |= (uint64_t)counts << (id % 64u);
    }
}

BUSTER_WF_COLD
static void wf_opt_finish_unit_cold(WfEngine* eng)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->capture_active && !opt->unit_finished && !eng->failed)
    {
        opt->unit_finished = true;
        WfOptUnitStore* const s = &opt->store;
        if (eng->fn_defined_again)
        {
            wf_opt_check_defined_once_cold(eng);
        }
        s->name_max = 0u; // nothing is declared any more
#if BUSTER_WF_CHECK_LABELS
        wf_eh_optimized_count = 0u;
#endif
        s->name_sid = 0u;
        WfTile* const tile = eng->tile;
        uint8_t* const saved_kind = tile->kind;
        uint32_t* const saved_data = tile->data;

        // Pass 1..3: Emit fallback functions unless capture_only is requested by an optimizing IR builder.
        if (!opt->cfg.capture_only)
        {
            // Pass 1: Emit all non-deferred captured functions in definition order (preserving exact linkage & ordering).
            for (uint32_t fi = 0u; fi < s->fn_count && !eng->failed; fi += 1u)
            {
                WfOptFnDesc* const fn = &s->fns[fi];
                if ((fn->flags & BUSTER_WF_OPT_FN_DEFERRED_INLINE) == 0u || fn->spmd != NULL)
                {
                    // In unity units, unreferenced plain static non-used functions stay deferred (matching -O0). In others, those that go
                    // into their callers do.
                    const bool unreferenced = ((fn->flags & BUSTER_WF_OPT_FN_STATIC) != 0u) &&
                                              ((fn->flags & BUSTER_WF_OPT_FN_KEEP) == 0u) &&
                                              eng->ident_sym_idx[fn->name_id] == 0u;
                    bool waits = unreferenced && eng->lazy_static_fns && fn->spmd == NULL;
#if BUSTER_WF_OPT_CODEGEN
                    waits = waits || (unreferenced && wf_opt_codegen_waits(&wf_opt_cg, eng, fn, saved_kind, saved_data));
#endif
                    if (waits)
                    {
                        fn->flags |= BUSTER_WF_OPT_FN_DEFERRED_INLINE;
                    }
                    else
                    {
                        wf_opt_lower_captured_fallback_fn(eng, fn, saved_kind, saved_data);
                    }
                }
            }

            // Pass 2: Mark alias targets and `used`-declared deferred functions.
            (void)wf_opt_names_for(eng, BUSTER_WF_OPT_NAMES_END);
            for (uint32_t ai = 0u; ai < eng->sym_alias_count && !eng->failed; ai += 1u)
            {
                const uint32_t tid = eng->sym_aliases[ai].target_id;
                if (tid != 0u && eng->ident_sym_idx[tid] == 0u)
                {
                    const uint32_t tlen = (uint32_t)eng->ident_str_len[tid];
                    const char* const tname = (const char*)wf_ident_ptr(eng, tid);
                    for (uint32_t fi = 0u; fi < s->fn_count; fi += 1u)
                    {
                        const uint32_t fid = s->fns[fi].name_id;
                        bool match = fid == tid;
                        if (!match && eng->has_asm_renames && eng->ident_asm_off[fid] != 0u && eng->ident_sym_idx[fid] == 0u)
                        {
                            uint32_t flen = 0u;
                            const char* const fname = wf_ident_elf_name_cold(eng, fid, &flen);
                            match = fname != NULL && flen == tlen && memcmp(fname, tname, tlen) == 0;
                        }
                        if (match && (s->fns[fi].flags & BUSTER_WF_OPT_FN_DEFERRED_INLINE) != 0u &&
                            (((s->fns[fi].flags & BUSTER_WF_OPT_FN_C99_INLINE) == 0u) ||
                             wf_bind_fn_needs_extdef(eng->binds[fid])))
                        {
                            wf_name_deferred_fn_cold(eng, fid);
                            break;
                        }
                    }
                }
            }
            for (uint32_t fi = 0u; eng->keep_fn_count != 0u && fi < s->fn_count && !eng->failed; fi += 1u)
            {
                const WfOptFnDesc* const fn = &s->fns[fi];
                if ((wf_ident_link(eng, fn->name_id) & BUSTER_WF_LINK_LOG_KEEP) != 0u && (fn->flags & BUSTER_WF_OPT_FN_DEFERRED_INLINE) != 0u &&
                    ((fn->flags & BUSTER_WF_OPT_FN_C99_INLINE) == 0u || wf_bind_fn_needs_extdef(eng->binds[fn->name_id])))
                {
                    wf_name_deferred_fn_cold(eng, fn->name_id);
                }
            }
            for (uint32_t fi = 0u; fi < s->fn_count && !eng->failed; fi += 1u)
            {
                WfOptFnDesc* const fn = &s->fns[fi];
                if ((fn->flags & (BUSTER_WF_OPT_FN_DEFERRED_INLINE | BUSTER_WF_OPT_FN_C99_INLINE)) !=
                    (BUSTER_WF_OPT_FN_DEFERRED_INLINE | BUSTER_WF_OPT_FN_C99_INLINE))
                {
                    // It has code of its own, or gets it when something refers to it.
                }
                else if (!wf_bind_fn_needs_extdef(eng->binds[fn->name_id]))
                {
                    fn->flags |= BUSTER_WF_OPT_FN_NO_EXTDEF;
                }
                else if (eng->ident_sym_idx[fn->name_id] == 0u)
                {
                    wf_name_deferred_fn_cold(eng, fn->name_id);
                }
            }

            // Pass 3: Fixpoint worklist over referenced deferred static/inline functions (reverse walk for unity units). Those that only
            // -O0's code refers to are checked once a walk finds nothing to compile. Until then the optimizer's code may still refer to them:
            // a function is read for its callers before its own code, which may be -O0's for the check, is there.
            bool progress = true;
            bool rest = false;
            uint32_t asm_checked_syms = 0u;
            eng->emitting_deferred = true;
            while ((progress || !rest) && !eng->failed)
            {
                rest = !progress;
                progress = false;
                for (uint32_t it = 0u; it < s->fn_count && !eng->failed; it += 1u)
                {
                    const uint32_t fi = eng->lazy_static_fns ? (s->fn_count - 1u - it) : it;
                    WfOptFnDesc* const fn = &s->fns[fi];
                    if ((fn->flags & (BUSTER_WF_OPT_FN_DEFERRED_INLINE | BUSTER_WF_OPT_FN_EMITTED)) != BUSTER_WF_OPT_FN_DEFERRED_INLINE)
                    {
                        continue;
                    }
                    if ((fn->flags & BUSTER_WF_OPT_FN_NO_EXTDEF) != 0u)
                    {
                        continue;
                    }
                    const uint32_t sid = eng->ident_sym_idx[fn->name_id];
                    if (sid != 0u && eng->syms[sid].shndx == 0u)
                    {
                        progress = true;
                        wf_opt_lower_captured_fallback_fn(eng, fn, saved_kind, saved_data);
                    }
#if BUSTER_WF_OPT_CODEGEN
                    else if (rest && sid == 0u && wf_opt_codegen_is_left(&wf_opt_cg, fn))
                    {
                        progress = true;
                        (void)wf_opt_names_for(eng, fi);
                        wf_opt_codegen_check_left(&wf_opt_cg, eng, fn, saved_kind, saved_data);
                    }
#endif
                }
                if (!progress && !eng->failed && eng->has_asm_renames && eng->sym_count != asm_checked_syms)
                {
                    asm_checked_syms = eng->sym_count;
                    WfAsmUndefSet asm_set;
                    if (wf_asm_undef_set_init_cold(eng, &asm_set) || wf_asm_any_plain_undef_match_cold(eng))
                    {
                        for (uint32_t fi = 0u; fi < s->fn_count && !eng->failed; fi += 1u)
                        {
                            const WfOptFnDesc* const fn = &s->fns[fi];
                            if ((fn->flags & (BUSTER_WF_OPT_FN_DEFERRED_INLINE | BUSTER_WF_OPT_FN_EMITTED | BUSTER_WF_OPT_FN_NO_EXTDEF)) ==
                                    BUSTER_WF_OPT_FN_DEFERRED_INLINE &&
                                eng->ident_sym_idx[fn->name_id] == 0u && wf_asm_undef_set_matches_cold(eng, &asm_set, fn->name_id))
                            {
                                wf_name_deferred_fn_cold(eng, fn->name_id);
                                progress = true;
                            }
                        }
                    }
                }
            }
            eng->emitting_deferred = false;
            (void)wf_opt_names_for(eng, BUSTER_WF_OPT_NAMES_END);
            tile->kind = saved_kind;
            tile->data = saved_data;
#if BUSTER_WF_OPT_CODEGEN
            wf_opt_codegen_end(&wf_opt_cg);
#endif
        }

        // Finalize capture telemetry stats (Opt-1.2).
        opt->stats.name_log_entries = s->name_count;
        opt->stats.tok_bytes_used = (uint64_t)s->tok_kind_used + (uint64_t)s->tok_data_used * 4u;
        opt->stats.capture_total_bytes =
            opt->stats.tok_bytes_used +
            (uint64_t)s->fn_count * sizeof(WfOptFnDesc) +
            (uint64_t)s->param_used * 3u * sizeof(uint32_t) +
            (uint64_t)s->line_span_used * sizeof(WfOptLineSpan) +
            (uint64_t)s->name_count * sizeof(WfOptNameLog) +
            (uint64_t)s->fallback_ref_used * sizeof(uint32_t);
    }
}

// A line for each captured function, `wf_opt_fn: INDEX NAME STATE`: the index is --bisect-fn's, and the state says whose code
// the object has, with ` verified` when --opt-verify's checkers accepted it. src/tests/compiler/opt/diff.c reads it.
BUSTER_WF_COLD
static void wf_opt_list_functions_cold(const WfEngine* eng, FILE* out)
{
    const WfOptUnitStore* const s = &eng->opt->store;
    for (uint32_t fi = 0u; fi < s->fn_count; fi += 1u)
    {
        const WfOptFnDesc* const fn = &s->fns[fi];
        const bool emitted = (fn->flags & BUSTER_WF_OPT_FN_EMITTED) != 0u;
        const bool fell_back = (fn->flags & BUSTER_WF_OPT_FN_FELL_BACK_O0) != 0u;
        const bool verified = emitted && !fell_back && (fn->flags & BUSTER_WF_OPT_FN_VERIFIED) != 0u;
        fprintf(out, "wf_opt_fn: %u %.*s %s%s\n", fi, (int)eng->ident_str_len[fn->name_id], (const char*)wf_ident_ptr(eng, fn->name_id),
                !emitted ? "unused" : fell_back ? "O0" : "optimized", verified ? " verified" : "");
    }
}

BUSTER_WF_COLD
static void wf_opt_report_stats_cold(const WfEngine* eng, FILE* out)
{
    const WfOptCtx* const opt = eng->opt;
    if (opt != NULL)
    {
        const WfOptCaptureStats* const st = &opt->stats;
        fprintf(out,
                "wf_opt_capture: fns=%u deferred=%u body_toks=%u params=%u line_spans=%u name_log=%u name_swaps=%llu "
                "fallback_fns=%u fallback_refs=%u tok_bytes=%llu total_bytes=%llu\n",
                st->captured_fns, st->captured_deferred_fns, st->captured_body_toks, st->captured_params,
                st->captured_line_spans, st->name_log_entries, (unsigned long long)st->name_swaps,
                st->fallback_fns, st->fallback_refs_total,
                (unsigned long long)st->tok_bytes_used, (unsigned long long)st->capture_total_bytes);
    }
}
