// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path seam implementation (#5520, #5522 Opt-1):
//   - Opt-1.2: WfOptUnitStore persistent per-unit function capture & O(1) definition-time binding journal.
//   - Opt-1.3: Opt-only C17 canonical type/qualifier/fn-sig/attribute/TBAA side tables (zero -O0 struct growth).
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
static void wf_opt_seed_predefs_cold(WfEngine* eng)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->cfg.opt_active)
    {
        const WfOptCfg* const cfg = &opt->cfg;
        if (cfg->opt_level != WF_OPT_O0)
        {
            const uint32_t noinl_id = wf_pp_intern_raw(eng, (const uint8_t*)"__NO_INLINE__", 13u);
            if (!cfg->no_inline)
            {
                wf_pp_undef_id(eng, noinl_id);
            }
            wf_pp_define_cstr_line_cold(eng, "__OPTIMIZE__ 1");
            if (cfg->opt_level == WF_OPT_OS || cfg->opt_level == WF_OPT_OZ)
            {
                wf_pp_define_cstr_line_cold(eng, "__OPTIMIZE_SIZE__ 1");
            }
        }
        if (cfg->fast_math)
        {
            wf_pp_define_cstr_line_cold(eng, "__FAST_MATH__ 1");
            wf_pp_define_cstr_line_cold(eng, "__FINITE_MATH_ONLY__ 1");
            wf_pp_define_cstr_line_cold(eng, "__NO_MATH_ERRNO__ 1");
        }
        else if (cfg->no_math_errno)
        {
            wf_pp_define_cstr_line_cold(eng, "__NO_MATH_ERRNO__ 1");
        }
        if (cfg->pic)
        {
            wf_pp_define_cstr_line_cold(eng, "__PIC__ 2");
            wf_pp_define_cstr_line_cold(eng, "__pic__ 2");
        }
        else if (cfg->pie)
        {
            wf_pp_define_cstr_line_cold(eng, "__PIC__ 2");
            wf_pp_define_cstr_line_cold(eng, "__pic__ 2");
            wf_pp_define_cstr_line_cold(eng, "__PIE__ 2");
            wf_pp_define_cstr_line_cold(eng, "__pie__ 2");
        }

        // Baseline x86-64 macros come from the seeded predefines (#5611); the k8 tuning macros name only the
        // unspecialized x86-64 target, as clang omits them for x86-64-v2 and later.
        if (cfg->arch != WF_OPT_ARCH_X86_64)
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
        const uint64_t isa = cfg->isa_mask;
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
static bool wf_opt_check_fallback_compat(const WfOptCfg* cfg, const char** out_reason)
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
    else if (cfg->fp_contract == WF_OPT_FP_CONTRACT_FAST)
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
// of its members are merged (3.2.3). So a vector of its whole size has to be at its start, and any other member has to be
// SSE in the first eightbyte, or a vector register's worth at the start. An empty member or an array of no elements has no
// class. *IN_ARRAY says that the vector is an array's element, whose address needs no `&`. Where clang differs from that (it puts a union of a vector and int[8] in a register, and a vector beside an empty
// member in memory), gcc doesn't.
typedef struct WfOptWideFrame WfOptWideFrame;
struct WfOptWideFrame
{
    uint32_t id;
    uint32_t idx;
    uint32_t off;
    bool is_arr;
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
    bool whole = false; // a vector of the whole size was found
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
                if (si.is_vector)
                {
                    // One of 4 bytes or fewer is INTEGER, one of a single double is MEMORY (#6048), and of __int128 lanes only
                    // 16 bytes go in a register.
                    const uint32_t lane = wf_vec_elem_ty(eng, eff_item);
                    fits = si.size == 0u || (off == 0u && (si.size == 8u ? !wf_ty_is_f64(lane) : si.size == 16u || (si.size > 16u && !wf_ty_is_i128(lane))));
                    whole = whole || (fits && si.size == size);
                }
                else if (wf_si_is_complex(&si))
                {
                    fits = si.size == 8u && off == 0u; // float _Complex
                }
                else if (si.first_field != 0u)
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
    opt->next_enum_id = 1u;
    opt->next_tbaa_record = BUSTER_WF_TBAA_RECORD_BASE;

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
    opt->type_cap = BUSTER_WF_OPT_MAX_TYPES;
    opt->type_hash_cap = BUSTER_WF_OPT_TYPE_HASH_INIT;
    opt->fn_sig_cap = BUSTER_WF_OPT_MAX_FN_SIGS;
    opt->fn_sig_param_cap = BUSTER_WF_OPT_MAX_SIG_PARAMS;
    opt->attr_cap = BUSTER_WF_OPT_MAX_ATTRS;
    opt->str_cap = BUSTER_WF_OPT_MAX_STR_POOL;
    opt->ident_meta_cap = BUSTER_WF_MAX_IDENTS;
    opt->pending_decl_cap = BUSTER_WF_OPT_MAX_PENDING_DECLS;
    opt->struct_meta_cap = BUSTER_WF_MAX_STRUCTS;
    opt->field_meta_cap = 262144u;
    opt->sym_seen_cap = BUSTER_WF_MAX_SYMS;

    // Single contiguous MAP_NORESERVE slab (1 mmap + 1 madvise + 1 munmap -> zero extra VMA churn).
    size_t off = 0u;
    const size_t off_tok = off;
    const size_t sz_tok = wf_opt_align_up((size_t)s->tok_cap * 5u, 4096u);
    off += sz_tok;
    const size_t off_fns = off;
    off = wf_opt_align_up(off + (size_t)s->fn_cap * sizeof(WfOptFnDesc), 4096u);
    const size_t off_params = off;
    off = wf_opt_align_up(off + (size_t)s->param_cap * 3u * sizeof(uint32_t), 4096u);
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
    const size_t off_types = off;
    off = wf_opt_align_up(off + (size_t)opt->type_cap * sizeof(WfOptType), 4096u);
    const size_t off_thash = off;
    off = wf_opt_align_up(off + (size_t)BUSTER_WF_OPT_TYPE_HASH_CAP * sizeof(uint32_t), 4096u);
    const size_t off_fsigs = off;
    off = wf_opt_align_up(off + (size_t)opt->fn_sig_cap * sizeof(WfOptFnSig), 4096u);
    const size_t off_fsigp = off;
    off = wf_opt_align_up(off + (size_t)opt->fn_sig_param_cap * sizeof(WfOptTypeId), 4096u);
    const size_t off_attrs = off;
    off = wf_opt_align_up(off + (size_t)opt->attr_cap * sizeof(WfOptDeclAttr), 4096u);
    const size_t off_str = off;
    off = wf_opt_align_up(off + (size_t)opt->str_cap, 4096u);
    const size_t off_imeta = off;
    off = wf_opt_align_up(off + (size_t)opt->ident_meta_cap * sizeof(WfOptIdentMeta), 4096u);
    const size_t off_smeta = off;
    off = wf_opt_align_up(off + (size_t)opt->struct_meta_cap * sizeof(WfOptStructMeta), 4096u);
    const size_t off_fmeta = off;
    off = wf_opt_align_up(off + (size_t)opt->field_meta_cap * sizeof(WfOptFieldMeta), 4096u);
    const size_t off_dident = off;
    off = wf_opt_align_up(off + (size_t)opt->ident_meta_cap * sizeof(uint32_t), 4096u);
    const size_t off_dstruct = off;
    off = wf_opt_align_up(off + (size_t)opt->struct_meta_cap * sizeof(uint32_t), 4096u);
    const size_t off_dfield = off;
    off = wf_opt_align_up(off + (size_t)opt->field_meta_cap * sizeof(uint32_t), 4096u);
    const size_t off_sgen = off;
    off = wf_opt_align_up(off + (size_t)opt->sym_seen_cap * sizeof(uint32_t), 4096u);
    const size_t off_phead = off;
    off = wf_opt_align_up(off + (size_t)opt->ident_meta_cap * sizeof(uint32_t), 4096u);
    const size_t off_pdecls = off;
    off = wf_opt_align_up(off + (size_t)opt->pending_decl_cap * sizeof(WfOptPendingDecl), 4096u);
    const size_t off_fkinds = off;
    off = wf_opt_align_up(off + (size_t)BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD, 4096u);
    const size_t off_fdatas = off;
    off = wf_opt_align_up(off + ((size_t)BUSTER_WF_TILE_MAX + BUSTER_WF_TILE_PAD) * sizeof(uint32_t), 4096u);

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
        s->param_opt_tys = (WfOptTypeId*)(s->param_wf_tys + s->param_cap);
        s->line_spans = (WfOptLineSpan*)(base + off_lines);
        s->name_log = (WfOptNameLog*)(base + off_nlog);
        s->name_is = base + off_nis;
        s->name_fn = BUSTER_WF_OPT_NAMES_END;
        s->fallback_refs = (uint32_t*)(base + off_frefs);
        opt->types = (WfOptType*)(base + off_types);
        opt->type_hash = (uint32_t*)(base + off_thash);
        opt->fn_sigs = (WfOptFnSig*)(base + off_fsigs);
        opt->fn_sig_params = (WfOptTypeId*)(base + off_fsigp);
        opt->attrs = (WfOptDeclAttr*)(base + off_attrs);
        opt->str_pool = (char*)(base + off_str);
        opt->ident_meta = (WfOptIdentMeta*)(base + off_imeta);
        opt->pending_decl_head = (uint32_t*)(base + off_phead);
        opt->pending_decls = (WfOptPendingDecl*)(base + off_pdecls);
        opt->fn_kinds = (uint8_t*)(base + off_fkinds);
        opt->fn_datas = (uint32_t*)(base + off_fdatas);
        opt->pending_decl_count = 1u;
        opt->pending_decl_active = 0u;
        opt->struct_meta = (WfOptStructMeta*)(base + off_smeta);
        opt->struct_from = (uint32_t*)(base + off_sfrom);
        opt->field_meta = (WfOptFieldMeta*)(base + off_fmeta);
        opt->dirty_idents = (uint32_t*)(base + off_dident);
        opt->dirty_structs = (uint32_t*)(base + off_dstruct);
        opt->dirty_fields = (uint32_t*)(base + off_dfield);
        opt->sym_seen_gen = (uint32_t*)(base + off_sgen);

        opt->type_count = 1u; // 0 = WF_OPT_TY_INVALID
        opt->fn_sig_count = 1u;
        opt->attr_count = 1u;
        opt->str_used = 1u;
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

static inline uint32_t wf_opt_type_hash_val(const WfOptType* t)
{
    uint64_t h = ((uint64_t)t->kind) | ((uint64_t)t->quals << 8) | ((uint64_t)t->flags << 16) | ((uint64_t)t->target << 24);
    h ^= ((uint64_t)t->aux << 32) | (uint64_t)t->tbaa_class;
    h ^= (uint64_t)t->align * UINT64_C(0x9e3779b97f4a7c15);
    h ^= h >> 33;
    h *= UINT64_C(0xff51afd7ed558ccd);
    h ^= h >> 33;
    return (uint32_t)h;
}

static inline void wf_opt_touch_ident(WfOptCtx* opt, uint32_t id)
{
    const WfOptIdentMeta* const m = &opt->ident_meta[id];
    if ((m->opt_ty | m->attr_idx | m->attr_flags | m->latest_name_log) == 0u &&
        opt->dirty_ident_count < opt->ident_meta_cap)
    {
        opt->dirty_idents[opt->dirty_ident_count++] = id;
    }
}

static inline void wf_opt_touch_struct(WfOptCtx* opt, uint32_t sid)
{
    const WfOptStructMeta* const m = &opt->struct_meta[sid];
    if ((m->tag_id | m->opt_ty | m->attr_flags | m->is_union | m->is_packed | m->fields_captured) == 0u &&
        opt->dirty_struct_count < opt->struct_meta_cap)
    {
        opt->dirty_structs[opt->dirty_struct_count++] = sid;
    }
}

static inline void wf_opt_touch_field(WfOptCtx* opt, uint32_t fi)
{
    const WfOptFieldMeta* const m = &opt->field_meta[fi];
    if ((m->opt_ty | m->attr_flags | m->align) == 0u &&
        opt->dirty_field_count < opt->field_meta_cap)
    {
        opt->dirty_fields[opt->dirty_field_count++] = fi;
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
        if (opt->pending_decl_active != 0u)
        {
            for (uint32_t idx = 1u; idx < opt->pending_decl_count; idx += 1u)
            {
                const uint32_t pid = opt->pending_decls[idx].ident_id;
                if (pid != 0u && pid < opt->ident_meta_cap)
                {
                    opt->pending_decl_head[pid] = 0u;
                }
            }
        }
        opt->pending_decl_count = 1u;
        opt->pending_decl_active = 0u;
        opt->materializing_decl = false;
        if (opt->dirty_struct_count < opt->struct_meta_cap)
        {
            for (uint32_t i = 0u; i < opt->dirty_struct_count; i += 1u)
            {
                opt->struct_meta[opt->dirty_structs[i]] = (WfOptStructMeta){ 0 };
            }
        }
        else
        {
            const uint32_t scnt = eng->struct_count + 1u;
            if (scnt <= opt->struct_meta_cap)
            {
                memset(opt->struct_meta, 0, (size_t)scnt * sizeof(WfOptStructMeta));
            }
        }
        if (opt->dirty_field_count < opt->field_meta_cap)
        {
            for (uint32_t i = 0u; i < opt->dirty_field_count; i += 1u)
            {
                opt->field_meta[opt->dirty_fields[i]] = (WfOptFieldMeta){ 0 };
            }
        }
        else
        {
            const uint32_t fcnt = eng->struct_field_count + 1u;
            if (fcnt <= opt->field_meta_cap)
            {
                memset(opt->field_meta, 0, (size_t)fcnt * sizeof(WfOptFieldMeta));
            }
        }
        opt->dirty_ident_count = 0u;
        opt->dirty_struct_count = 0u;
        opt->dirty_field_count = 0u;
        if (opt->type_count > 1u)
        {
            const uint32_t hcap = opt->type_hash_cap;
            const uint32_t hmask = hcap - 1u;
            for (uint32_t ti = 1u; ti < opt->type_count; ti += 1u)
            {
                if (opt->types[ti].kind == WF_OPT_TY_FUNC)
                {
                    continue;
                }
                uint32_t slot = wf_opt_type_hash_val(&opt->types[ti]) & hmask;
                while (opt->type_hash[slot] != 0u)
                {
                    opt->type_hash[slot] = 0u;
                    slot = (slot + 1u) & hmask;
                }
            }
        }
        opt->type_hash_cap = BUSTER_WF_OPT_TYPE_HASH_INIT;
        opt->type_hash_used = 0u;
        memset(opt->prim_ty, 0, sizeof(opt->prim_ty));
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
        opt->type_count = 1u;
        opt->fn_sig_count = 1u;
        opt->fn_sig_param_used = 0u;
        opt->attr_count = 1u;
        opt->str_used = 1u;
        opt->id_atomic = 0u;
        opt->next_enum_id = 1u;
        opt->next_tbaa_record = BUSTER_WF_TBAA_RECORD_BASE;
        opt->cur_fp_contract = opt->cfg.fp_contract;
        opt->cur_fenv_access = 0u;
        opt->capture_active = false;
        opt->unit_finished = false;
        opt->emitting_fallback = false;
        opt->b1_lacks = 0u;
        opt->fallback_diag[0] = '\0';
        opt->stream_spec = (WfOptSpecRes){ 0 };
        memset(&opt->stats, 0, sizeof(opt->stats));
    }
}

static WfOptTypeId wf_opt_intern_type(WfOptCtx* opt, WfOptType t);

// Whether the units' functions are captured, which needs every declaration as it stands.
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
        opt->stream_spec = (WfOptSpecRes){ 0 };
        if (opt->capture_active)
        {
            // Promote packed token store to 2 MB THP on large single-TU compiles (>= 1 MB source) to cut minor faults.
            WfOptUnitStore* const s = &opt->store;
            if (!s->tok_huge && eng->src_len >= (1u << 20))
            {
                (void)madvise(s->tok_data, (size_t)s->tok_cap * 5u, MADV_HUGEPAGE);
                s->tok_huge = true;
            }
            // Cache `_Atomic` identifier ID once per unit (zero change to -O0 wf_keywords[]).
            opt->id_atomic = wf_intern_one(eng, (const uint8_t*)"_Atomic", 7u, NULL);
            // Pre-intern unqualified primitive types (1..21) once per unit for O(1) lookup without hashing.
            for (uint32_t k = WF_OPT_TY_VOID; k <= WF_OPT_TY_COMPLEX_LDOUBLE; k += 1u)
            {
                const WfOptType t = {
                    .kind = (uint8_t)k,
                    .quals = 0u,
                    .flags = 0u,
                    .meta_flags = 0u,
                    .target = 0u,
                    .aux = 0u,
                    .tbaa_class = 0u,
                    .align = 0u,
                };
                opt->prim_ty[k] = wf_opt_intern_type(opt, t);
            }
        }
    }
}

static inline bool wf_opt_is_atomic_tok(const WfEngine* eng, uint8_t kind, uint32_t data)
{
    return wf_tok_is_atomic_kw(kind, data) ||
           (kind == WF_TOK_IDENT && eng->opt != NULL && eng->opt->id_atomic != 0u && data == eng->opt->id_atomic);
}

static inline bool wf_opt_should_capture(const WfEngine* eng)
{
    return eng->opt != NULL && eng->opt->capture_active;
}

// ---------------------------------------------------------------------------
// 4. Canonical C17 Type Interner & TBAA Alias-Class Assignment (Opt-1.3)
// ---------------------------------------------------------------------------

static inline uint32_t wf_opt_default_tbaa(uint8_t kind, uint8_t flags, uint32_t target)
{
    static const uint8_t tbaa_lut[32] = {
        [WF_OPT_TY_INVALID] = BUSTER_WF_TBAA_UNIVERSAL,
        [WF_OPT_TY_VOID] = BUSTER_WF_TBAA_UNIVERSAL,
        [WF_OPT_TY_BOOL] = BUSTER_WF_TBAA_BOOL,
        [WF_OPT_TY_CHAR] = BUSTER_WF_TBAA_UNIVERSAL,
        [WF_OPT_TY_SCHAR] = BUSTER_WF_TBAA_UNIVERSAL,
        [WF_OPT_TY_UCHAR] = BUSTER_WF_TBAA_UNIVERSAL,
        [WF_OPT_TY_SHORT] = BUSTER_WF_TBAA_SHORT,
        [WF_OPT_TY_USHORT] = BUSTER_WF_TBAA_SHORT,
        [WF_OPT_TY_INT] = BUSTER_WF_TBAA_INT,
        [WF_OPT_TY_UINT] = BUSTER_WF_TBAA_INT,
        [WF_OPT_TY_LONG] = BUSTER_WF_TBAA_LONG,
        [WF_OPT_TY_ULONG] = BUSTER_WF_TBAA_LONG,
        [WF_OPT_TY_LLONG] = BUSTER_WF_TBAA_LLONG,
        [WF_OPT_TY_ULLONG] = BUSTER_WF_TBAA_LLONG,
        [WF_OPT_TY_INT128] = BUSTER_WF_TBAA_INT128,
        [WF_OPT_TY_UINT128] = BUSTER_WF_TBAA_INT128,
        [WF_OPT_TY_FLOAT] = BUSTER_WF_TBAA_FLOAT,
        [WF_OPT_TY_DOUBLE] = BUSTER_WF_TBAA_DOUBLE,
        [WF_OPT_TY_LDOUBLE] = BUSTER_WF_TBAA_LDOUBLE,
        [WF_OPT_TY_COMPLEX_FLOAT] = BUSTER_WF_TBAA_COMPLEX_FLOAT,
        [WF_OPT_TY_COMPLEX_DOUBLE] = BUSTER_WF_TBAA_COMPLEX_DOUBLE,
        [WF_OPT_TY_COMPLEX_LDOUBLE] = BUSTER_WF_TBAA_COMPLEX_LDOUBLE,
        [WF_OPT_TY_ENUM] = BUSTER_WF_TBAA_INT,
        [WF_OPT_TY_STRUCT] = BUSTER_WF_TBAA_UNIVERSAL,
        [WF_OPT_TY_UNION] = BUSTER_WF_TBAA_UNIVERSAL,
        [WF_OPT_TY_POINTER] = BUSTER_WF_TBAA_POINTER,
        [WF_OPT_TY_ARRAY] = BUSTER_WF_TBAA_UNIVERSAL,
        [WF_OPT_TY_FUNC] = BUSTER_WF_TBAA_UNIVERSAL,
        [WF_OPT_TY_VECTOR] = BUSTER_WF_TBAA_UNIVERSAL, // its lanes are also reached as objects of their own type (#5573)
    };
    uint32_t cls = BUSTER_WF_TBAA_UNIVERSAL;
    if ((flags & BUSTER_WF_OPT_TF_MAY_ALIAS) == 0u)
    {
        if (kind == WF_OPT_TY_STRUCT || kind == WF_OPT_TY_UNION)
        {
            cls = BUSTER_WF_TBAA_RECORD_BASE + target;
        }
        else if (kind <= WF_OPT_TY_VECTOR)
        {
            cls = tbaa_lut[kind];
        }
    }
    return cls;
}

BUSTER_WF_COLD
static void wf_opt_type_hash_grow_cold(WfOptCtx* opt)
{
    const uint32_t old_cap = opt->type_hash_cap;
    const uint32_t new_cap = old_cap << 1;
    if (new_cap <= BUSTER_WF_OPT_TYPE_HASH_CAP)
    {
        memset(opt->type_hash, 0, (size_t)old_cap * sizeof(uint32_t));
        const uint32_t nmask = new_cap - 1u;
        for (uint32_t ti = 1u; ti < opt->type_count; ti += 1u)
        {
            if (opt->types[ti].kind == WF_OPT_TY_FUNC)
            {
                continue;
            }
            uint32_t slot = wf_opt_type_hash_val(&opt->types[ti]) & nmask;
            while (opt->type_hash[slot] != 0u)
            {
                slot = (slot + 1u) & nmask;
            }
            opt->type_hash[slot] = ti;
        }
        opt->type_hash_cap = new_cap;
    }
}

static WfOptTypeId wf_opt_intern_type(WfOptCtx* opt, WfOptType t)
{
    WfOptTypeId result = 0u;
    if (opt != NULL && opt->initialized)
    {
        if (BUSTER_UNLIKELY(t.kind == WF_OPT_TY_FUNC))
        {
            if (opt->type_count < opt->type_cap)
            {
                t.meta_flags = 1u;
                t.tbaa_class = BUSTER_WF_TBAA_UNIVERSAL;
                t.ptr_cache = 0u;
                t.const_cache = 0u;
                t.pad1 = 0u;
                const WfOptTypeId nid = opt->type_count++;
                opt->types[nid] = t;
                result = nid;
            }
        }
        else
        {
            uint8_t mf = ((t.quals & (BUSTER_WF_OPT_Q_VOLATILE | BUSTER_WF_OPT_Q_ATOMIC)) != 0u) ? 1u : 0u;
            if ((t.kind == WF_OPT_TY_POINTER || t.kind == WF_OPT_TY_ARRAY) && t.target != 0u && t.target < opt->type_count)
            {
                mf |= opt->types[t.target].meta_flags;
            }
            t.meta_flags = mf;
            if (t.kind == WF_OPT_TY_ARRAY && t.target != 0u && t.target < opt->type_count)
            {
                t.tbaa_class = opt->types[t.target].tbaa_class;
            }
            else if (t.tbaa_class == 0u && (t.flags & BUSTER_WF_OPT_TF_MAY_ALIAS) == 0u)
            {
                t.tbaa_class = wf_opt_default_tbaa(t.kind, t.flags, t.target);
            }
            if ((t.flags & BUSTER_WF_OPT_TF_MAY_ALIAS) != 0u)
            {
                t.tbaa_class = BUSTER_WF_TBAA_UNIVERSAL;
            }
            t.ptr_cache = 0u;
            t.const_cache = 0u;
            t.pad1 = 0u;
            if (BUSTER_UNLIKELY(opt->type_hash_used * 2u >= opt->type_hash_cap && opt->type_hash_cap < BUSTER_WF_OPT_TYPE_HASH_CAP))
            {
                wf_opt_type_hash_grow_cold(opt);
            }
            const uint32_t hcap = opt->type_hash_cap;
            const uint32_t hmask = hcap - 1u;
            uint32_t slot = wf_opt_type_hash_val(&t) & hmask;
            for (uint32_t probe = 0u; probe < hcap; probe += 1u)
            {
                const uint32_t existing = opt->type_hash[slot];
                if (existing == 0u)
                {
                    if (opt->type_count < opt->type_cap)
                    {
                        const WfOptTypeId nid = opt->type_count++;
                        opt->types[nid] = t;
                        opt->type_hash[slot] = nid;
                        opt->type_hash_used += 1u;
                        result = nid;
                    }
                    break;
                }
                const WfOptType* const e = &opt->types[existing];
                if (e->kind == t.kind && e->quals == t.quals && e->flags == t.flags &&
                    e->target == t.target && e->aux == t.aux && e->tbaa_class == t.tbaa_class && e->align == t.align)
                {
                    result = existing;
                    break;
                }
                slot = (slot + 1u) & hmask;
            }
        }
    }
    return result;
}

static inline WfOptTypeId wf_opt_make_prim(WfOptCtx* opt, uint8_t kind, uint8_t quals, uint8_t flags, uint32_t align)
{
    WfOptTypeId id = 0u;
    if (quals == 0u && flags == 0u && align == 0u && kind < 24u && opt->prim_ty[kind] != 0u)
    {
        id = opt->prim_ty[kind];
    }
    else
    {
        const WfOptType t = {
            .kind = kind,
            .quals = quals,
            .flags = flags,
            .meta_flags = 0u,
            .target = 0u,
            .aux = 0u,
            .tbaa_class = 0u,
            .align = align,
        };
        id = wf_opt_intern_type(opt, t);
    }
    return id;
}

static inline WfOptTypeId wf_opt_make_ptr(WfOptCtx* opt, WfOptTypeId pointee, uint8_t ptr_quals, uint8_t ptr_flags, uint32_t static_ext)
{
    WfOptTypeId id = 0u;
    if (ptr_quals == 0u && ptr_flags == 0u && static_ext == 0u && pointee != 0u && pointee < opt->type_count)
    {
        id = opt->types[pointee].ptr_cache;
        if (id == 0u)
        {
            const WfOptType t = {
                .kind = WF_OPT_TY_POINTER,
                .quals = 0u,
                .flags = 0u,
                .meta_flags = 0u,
                .target = pointee,
                .aux = 0u,
                .tbaa_class = BUSTER_WF_TBAA_POINTER,
                .align = 0u,
            };
            id = wf_opt_intern_type(opt, t);
            opt->types[pointee].ptr_cache = id;
        }
    }
    else
    {
        const WfOptType t = {
            .kind = WF_OPT_TY_POINTER,
            .quals = ptr_quals,
            .flags = ptr_flags,
            .meta_flags = 0u,
            .target = pointee,
            .aux = static_ext,
            .tbaa_class = BUSTER_WF_TBAA_POINTER,
            .align = 0u,
        };
        id = wf_opt_intern_type(opt, t);
    }
    return id;
}

static inline WfOptTypeId wf_opt_make_array(WfOptCtx* opt, WfOptTypeId elem, uint32_t count)
{
    const uint8_t eq = (elem != 0u && elem < opt->type_count)
                           ? (uint8_t)(opt->types[elem].quals & BUSTER_WF_OPT_Q_VOLATILE)
                           : 0u;
    const WfOptType t = {
        .kind = WF_OPT_TY_ARRAY,
        .quals = eq,
        .flags = 0u,
        .meta_flags = 0u,
        .target = elem,
        .aux = count,
        .tbaa_class = 0u,
        .align = 0u,
    };
    return wf_opt_intern_type(opt, t);
}

// Qualifiers on an array type apply to its element type (C17 6.7.3p9), down through any nested array dimensions.
BUSTER_WF_COLD
static WfOptTypeId wf_opt_add_quals_array_cold(WfOptCtx* opt, WfOptTypeId base, uint8_t quals, uint8_t flags, uint32_t align)
{
    WfOptType layers[BUSTER_WF_MAX_DIMS];
    uint32_t nd = 0u;
    WfOptTypeId cur = base;
    while (nd < BUSTER_WF_MAX_DIMS && cur != 0u && cur < opt->type_count && opt->types[cur].kind == WF_OPT_TY_ARRAY)
    {
        layers[nd++] = opt->types[cur];
        cur = opt->types[cur].target;
    }
    if (cur != 0u && cur < opt->type_count)
    {
        WfOptType inner = opt->types[cur];
        inner.quals |= quals;
        inner.flags |= (uint8_t)(flags & BUSTER_WF_OPT_TF_MAY_ALIAS);
        if ((inner.flags & BUSTER_WF_OPT_TF_MAY_ALIAS) != 0u)
        {
            inner.tbaa_class = BUSTER_WF_TBAA_UNIVERSAL;
        }
        cur = wf_opt_intern_type(opt, inner);
    }
    for (uint32_t i = nd; i > 0u; i -= 1u)
    {
        WfOptType arr = layers[i - 1u];
        arr.target = cur;
        arr.quals |= (uint8_t)(quals & BUSTER_WF_OPT_Q_VOLATILE);
        if (i == 1u)
        {
            arr.flags |= flags;
            if (align > arr.align)
            {
                arr.align = align;
            }
        }
        cur = wf_opt_intern_type(opt, arr);
    }
    return cur;
}

static inline WfOptTypeId wf_opt_add_quals(WfOptCtx* opt, WfOptTypeId base, uint8_t quals, uint8_t flags, uint32_t align)
{
    WfOptTypeId result = base;
    if (base != 0u && base < opt->type_count && (quals != 0u || flags != 0u || align != 0u))
    {
        if (BUSTER_UNLIKELY(opt->types[base].kind == WF_OPT_TY_ARRAY && quals != 0u))
        {
            result = wf_opt_add_quals_array_cold(opt, base, quals, flags, align);
        }
        else if (quals == BUSTER_WF_OPT_Q_CONST && flags == 0u && align == 0u)
        {
            if ((opt->types[base].quals & BUSTER_WF_OPT_Q_CONST) != 0u)
            {
                result = base;
            }
            else if (opt->types[base].const_cache != 0u)
            {
                result = opt->types[base].const_cache;
            }
            else
            {
                WfOptType t = opt->types[base];
                t.quals |= BUSTER_WF_OPT_Q_CONST;
                result = wf_opt_intern_type(opt, t);
                opt->types[base].const_cache = result;
            }
        }
        else
        {
            WfOptType t = opt->types[base];
            t.quals |= quals;
            t.flags |= flags;
            if (align > t.align)
            {
                t.align = align;
            }
            if ((t.flags & BUSTER_WF_OPT_TF_MAY_ALIAS) != 0u)
            {
                t.tbaa_class = BUSTER_WF_TBAA_UNIVERSAL;
            }
            result = wf_opt_intern_type(opt, t);
        }
    }
    return result;
}

// Proven readable element extent for T4/T5 legality (#4970, #4971, #5522):
//   - Known-size array object (WF_OPT_TY_ARRAY, aux > 0) -> returns aux.
//   - C17 T[static N] parameter (WF_OPT_TY_POINTER with BUSTER_WF_OPT_TF_STATIC_EXTENT) -> returns aux (N).
//   - Plain pointer or decayed T[N] parameter without `static` -> returns 0 (refusal!).
static inline uint32_t wf_opt_proven_extent(const WfOptCtx* opt, WfOptTypeId tid)
{
    uint32_t extent = 0u;
    if (opt != NULL && tid != 0u && tid < opt->type_count)
    {
        const WfOptType* const t = &opt->types[tid];
        if (t->kind == WF_OPT_TY_ARRAY)
        {
            extent = t->aux;
        }
        else if (t->kind == WF_OPT_TY_POINTER && (t->flags & BUSTER_WF_OPT_TF_STATIC_EXTENT) != 0u)
        {
            extent = t->aux;
        }
    }
    return extent;
}

static uint32_t wf_opt_add_fn_sig(WfOptCtx* opt, WfOptTypeId ret_ty, const WfOptTypeId* params, uint32_t nparams, bool is_variadic, bool is_kr)
{
    uint32_t sig_id = 0u;
    if (opt != NULL && opt->fn_sig_count < opt->fn_sig_cap && opt->fn_sig_param_used + nparams <= opt->fn_sig_param_cap)
    {
        const uint32_t poff = opt->fn_sig_param_used;
        if (nparams > 0u)
        {
            memcpy(opt->fn_sig_params + poff, params, (size_t)nparams * sizeof(WfOptTypeId));
            opt->fn_sig_param_used = poff + nparams;
        }
        sig_id = opt->fn_sig_count++;
        opt->fn_sigs[sig_id] = (WfOptFnSig){
            .ret_ty = ret_ty,
            .param_off = poff,
            .nparams = (uint16_t)nparams,
            .is_variadic = is_variadic ? 1u : 0u,
            .is_kr = is_kr ? 1u : 0u,
            .pad0 = 0u,
        };
    }
    return sig_id;
}

static WfOptTypeId wf_opt_make_func(WfOptCtx* opt, WfOptTypeId ret_ty, const WfOptTypeId* params, uint32_t nparams, bool is_variadic, bool is_kr)
{
    WfOptTypeId result = 0u;
    const uint32_t sig_id = wf_opt_add_fn_sig(opt, ret_ty, params, nparams, is_variadic, is_kr);
    if (BUSTER_LIKELY(opt != NULL && opt->initialized && opt->type_count < opt->type_cap))
    {
        const WfOptTypeId nid = opt->type_count++;
        opt->types[nid] = (WfOptType){
            .kind = WF_OPT_TY_FUNC,
            .quals = 0u,
            .flags = is_variadic ? BUSTER_WF_OPT_TF_VARIADIC : 0u,
            .meta_flags = 1u,
            .target = sig_id,
            .aux = nparams,
            .tbaa_class = BUSTER_WF_TBAA_UNIVERSAL,
            .align = 0u,
            .ptr_cache = 0u,
            .const_cache = 0u,
            .pad1 = 0u,
        };
        result = nid;
    }
    return result;
}

static uint32_t wf_opt_intern_str(WfOptCtx* opt, const char* s, uint32_t len)
{
    uint32_t off = 0u;
    if (opt != NULL && len > 0u && opt->str_used + len + 1u <= opt->str_cap)
    {
        off = opt->str_used;
        memcpy(opt->str_pool + off, s, len);
        opt->str_pool[off + len] = '\0';
        opt->str_used = off + len + 1u;
    }
    return off;
}

// Only allocate a WfOptDeclAttr payload slot when extra metadata (align/section/target) is present;
// boolean attribute flags already live directly in WfOptFnDesc.attr_flags / WfOptIdentMeta.attr_flags.
static uint32_t wf_opt_record_attr(WfOptCtx* opt, const WfOptDeclAttr* attr)
{
    uint32_t idx = 0u;
    if (opt != NULL && (attr->align != 0u || attr->section_len != 0u || attr->target_len != 0u) &&
        opt->attr_count < opt->attr_cap)
    {
        idx = opt->attr_count++;
        opt->attrs[idx] = *attr;
    }
    return idx;
}

// Synthesize a baseline WfOptType from a legacy 24-bit WfType (fallback when a decl wasn't pre-recorded).
BUSTER_WF_COLD
static WfOptTypeId wf_opt_make_vector_cold(WfOptCtx* opt, WfOptTypeId lane, uint8_t quals, uint8_t flags, uint32_t bytes, uint32_t align);

static WfOptTypeId wf_opt_type_from_wftype(const WfEngine* eng, WfOptCtx* opt, uint32_t wf_ty)
{
    uint32_t depth = (wf_ty & BUSTER_WF_TY_PTR_MASK) >> BUSTER_WF_TY_PTR_SHIFT;
    WfOptTypeId base = 0u;
    const uint32_t record = (wf_ty & BUSTER_WF_TY_STRUCT) != 0u ? (wf_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT : 0u;
    const bool vector = record != 0u && record <= eng->struct_count && eng->structs[record].is_vector;
    const uint32_t of = vector ? eng->structs[record].vec_elem_ty : wf_ty; // the lanes, which are no vectors themselves
    if ((wf_ty & BUSTER_WF_TY_STRUCT) != 0u && !vector)
    {
        const uint32_t sid = (wf_ty & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        const bool is_u = (sid < opt->struct_meta_cap) && (opt->struct_meta[sid].is_union != 0u);
        const uint32_t tag = (sid < opt->struct_meta_cap) ? opt->struct_meta[sid].tag_id : 0u;
        const WfOptType st = {
            .kind = is_u ? WF_OPT_TY_UNION : WF_OPT_TY_STRUCT,
            .quals = 0u,
            .flags = 0u,
            .meta_flags = 0u,
            .target = sid,
            .aux = tag,
            .tbaa_class = 0u,
            .align = 0u,
        };
        base = wf_opt_intern_type(opt, st);
    }
    else if (of == BUSTER_WF_TY_VOID)
    {
        base = wf_opt_make_prim(opt, WF_OPT_TY_VOID, 0u, 0u, 0u);
    }
    else if (wf_ty_is_bool(of))
    {
        base = wf_opt_make_prim(opt, WF_OPT_TY_BOOL, 0u, 0u, 0u);
    }
    else if (wf_ty_is_ldouble(of))
    {
        base = wf_opt_make_prim(opt, WF_OPT_TY_LDOUBLE, 0u, 0u, 0u);
    }
    else if (wf_ty_is_float(of))
    {
        base = wf_opt_make_prim(opt, wf_ty_is_f64(of) ? WF_OPT_TY_DOUBLE : WF_OPT_TY_FLOAT, 0u, 0u, 0u);
    }
    else if (wf_ty_is_i128(of))
    {
        base = wf_opt_make_prim(opt, (of & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_OPT_TY_UINT128 : WF_OPT_TY_INT128, 0u, 0u, 0u);
    }
    else if ((of & BUSTER_WF_TY_PTR_MASK) != 0u)
    {
        const uint32_t plog = (of >> BUSTER_WF_TY_PELEM_SHIFT) & 3u;
        const bool puns = (of & BUSTER_WF_TY_PUNSIGNED) != 0u;
        uint8_t k = WF_OPT_TY_INT;
        if (wf_ty_is_bool_pointee(of))
        {
            k = WF_OPT_TY_BOOL;
        }
        else if ((of & BUSTER_WF_TY_FLOAT) != 0u)
        {
            k = plog == 3u ? WF_OPT_TY_DOUBLE : (plog == 2u ? WF_OPT_TY_FLOAT : (plog == 1u ? WF_OPT_TY_LDOUBLE : (puns ? WF_OPT_TY_UINT128 : WF_OPT_TY_INT128)));
        }
        else if (plog == 0u)
        {
            k = puns ? WF_OPT_TY_UCHAR : WF_OPT_TY_CHAR;
        }
        else if (plog == 1u)
        {
            k = puns ? WF_OPT_TY_USHORT : WF_OPT_TY_SHORT;
        }
        else if (plog == 2u)
        {
            k = puns ? WF_OPT_TY_UINT : WF_OPT_TY_INT;
        }
        else
        {
            k = puns ? WF_OPT_TY_ULONG : WF_OPT_TY_LONG;
        }
        base = wf_opt_make_prim(opt, k, 0u, 0u, 0u);
    }
    else
    {
        const uint32_t slog = of & 3u;
        const bool uns = (of & BUSTER_WF_TY_UNSIGNED) != 0u;
        uint8_t k = WF_OPT_TY_INT;
        if (slog == 0u)
        {
            k = uns ? WF_OPT_TY_UCHAR : WF_OPT_TY_CHAR;
        }
        else if (slog == 1u)
        {
            k = uns ? WF_OPT_TY_USHORT : WF_OPT_TY_SHORT;
        }
        else if (slog == 2u)
        {
            k = uns ? WF_OPT_TY_UINT : WF_OPT_TY_INT;
        }
        else
        {
            k = uns ? WF_OPT_TY_ULONG : WF_OPT_TY_LONG;
        }
        base = wf_opt_make_prim(opt, k, 0u, 0u, 0u);
    }
    if (vector)
    {
        base = wf_opt_make_vector_cold(opt, base, 0u, 0u, eng->structs[record].size, 0u);
    }
    WfOptTypeId out = base;
    for (uint32_t d = 0u; d < depth; d += 1u)
    {
        out = wf_opt_make_ptr(opt, out, 0u, 0u, 0u);
    }
    return out;
}

// ---------------------------------------------------------------------------
// 5. The names of a function's definition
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

BUSTER_WF_COLD
static void wf_opt_materialize_ident_cold(WfEngine* eng, uint32_t id);
static void wf_opt_materialize_deps_in_range(
    WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t lo, uint32_t hi, bool all_idents);

// Whether a function's kept tokens are put together in opt->fn_kinds and fn_datas, not at KINDS: declarations that wait have theirs there still.
// The tile's second buffers are no place for them: that of kinds has the depths of parentheses by then, and that of data can be the memory where the
// constants in these very tokens are evaluated (WfEngine.const_stack).
static inline bool wf_opt_puts_apart(const WfEngine* eng, const uint8_t* kinds)
{
    return eng->opt != NULL && eng->opt->pending_decl_active != 0u && kinds == eng->main_tile->kind_buf0;
}

static inline void wf_opt_ensure_ident_meta(WfEngine* eng, uint32_t id)
{
    WfOptCtx* const opt = eng->opt;
    if (BUSTER_UNLIKELY(opt != NULL && opt->pending_decl_active != 0u))
    {
        wf_opt_materialize_ident_cold(eng, id);
    }
}

// Keeps what identifier ID means now, which the next write to the tables changes, for the functions stored so far.
// Raw version called from wf_opt_set_ident_meta (where ID is already materialized) to keep the call graph acyclic.
BUSTER_WF_COLD
static void wf_opt_log_name_raw_cold(WfEngine* eng, uint32_t id)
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
            .opt_ty = m->opt_ty,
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

BUSTER_WF_COLD
static void wf_opt_log_name_cold(WfEngine* eng, uint32_t id)
{
    wf_opt_ensure_ident_meta(eng, id);
    wf_opt_log_name_raw_cold(eng, id);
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
    WfOptIdentMeta* const m = &eng->opt->ident_meta[e->id];
    const WfOptNameLog now = {
        .id = e->id,
        .align = wf_object_align_code(eng, e->id),
        .opt_ty = m->opt_ty,
        .bind = eng->binds[e->id],
        .tag = eng->tag_struct_id[e->id],
        .ex = (uint16_t)(eng->ident_ty_extra[e->id] & BUSTER_WF_TYPE_CODE_MASK),
        .proto = eng->fn_proto_idx[e->id],
        .before = e->before,
        .under = e->under,
    };
    const uint64_t kept = wf_opt_bind_kept(now.bind, e->bind);
    m->opt_ty = e->opt_ty;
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
        const __m512i latest = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), m, _mm512_slli_epi32(id, 1), &eng->opt->ident_meta[0].latest_name_log, 8);
        for (uint32_t later = _mm512_mask_cmpgt_epu32_mask(m, latest, _mm512_set1_epi32((int)first)); later != 0u; later &= later - 1u)
        {
            wf_opt_own_name_cold(eng, datas[i + _tzcnt_u32(later)]);
        }
    }
}
_Static_assert(sizeof(WfOptIdentMeta) == 16u, "wf_opt_own_names scales an identifier by the size of its WfOptIdentMeta");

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
        }
    }
    s->name_top = _mm512_reduce_max_epu32(top);
    return (pragmas != 0u ? BUSTER_WF_OPT_BODY_PRAGMA : 0u) | (attributes != 0u ? BUSTER_WF_OPT_BODY_ATTRIBUTE : 0u) |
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

// A declaration of ident_id gives it the optimizer's type OPT_TY and attributes.
static inline void wf_opt_set_ident_meta(WfEngine* eng, uint32_t ident_id, WfOptTypeId opt_ty, uint32_t attr_flags, uint32_t attr_idx)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->capture_active && ident_id < opt->ident_meta_cap)
    {
        wf_opt_touch_ident(opt, ident_id);
        WfOptIdentMeta* const m = &opt->ident_meta[ident_id];
        // Each declaration of a function makes a type of its own. wf_opt_bind_changes_cold says when that matters. The type of a name that
        // isn't bound is no part of what it means.
        if (!opt->materializing_decl && m->opt_ty != opt_ty && eng->binds[ident_id] != 0u &&
            wf_bind_sym_kind(eng->binds[ident_id]) != WF_SYM_FUNC && wf_opt_name_is_stored(eng, ident_id))
        {
            wf_opt_log_name_raw_cold(eng, ident_id);
        }
        m->opt_ty = opt_ty;
        m->attr_flags |= attr_flags;
        m->attr_idx = attr_idx != 0u ? attr_idx : m->attr_idx;
    }
}

// Whether T (through pointers, arrays, or a function pointer's return type) has `volatile` anywhere.
BUSTER_WF_COLD
static bool wf_type_has_volatile_cold(WfEngine* eng, WfType t)
{
    bool has = false;
    for (uint32_t pass = 0u; pass < 2u && !has; pass += 1u)
    {
        uint32_t depth = 0u;
        bool more = true;
        while (more && !has)
        {
            const bool array = wf_type_is_array(t);
            const WfTypeCode own = array ? 0u : wf_type_own_quals(eng, t.code);
            has = (own & BUSTER_WF_TYPE_VOLATILE) != 0u;
            more = !has && (array || wf_type_is_pointer(t)) && depth + 1u < 16u;
            if (more)
            {
                t = wf_type_target(eng, t);
                depth += 1u;
            }
        }
        if (!has && pass == 0u && depth > 0u && wf_ty_is_fn_type(t.word))
        {
            t = wf_type_result(eng, t);
        }
        else
        {
            break;
        }
    }
    return has;
}

// The optimizer's type of T (without descending into a function's return type) if something in it is volatile, or else 0.
BUSTER_WF_COLD
static WfOptTypeId wf_opt_volatile_type_base_cold(WfEngine* eng, WfOptCtx* opt, WfType t)
{
    uint32_t counts[16];
    uint8_t quals[16];
    const uint32_t most = (uint32_t)(sizeof(counts) / sizeof(counts[0]));
    uint32_t depth = 0u;
    bool is_volatile = false;
    bool more = true;
    while (more)
    {
        // An array's qualifiers are its elements'.
        const bool array = wf_type_is_array(t);
        const WfTypeCode own = array ? 0u : wf_type_own_quals(eng, t.code);
        quals[depth] = (uint8_t)(((own & BUSTER_WF_TYPE_CONST) != 0u ? BUSTER_WF_OPT_Q_CONST : 0u) |
                                 ((own & BUSTER_WF_TYPE_VOLATILE) != 0u ? BUSTER_WF_OPT_Q_VOLATILE : 0u));
        const uint32_t aid = array ? wf_ty_arr_id(t.word) : 0u;
        const uint32_t count = array ? (aid <= eng->arr_count ? eng->arr_info[aid].elem_count : 0u) : UINT32_MAX;
        counts[depth] = array && wf_count_varies(count) ? 0u : count;
        is_volatile |= (own & BUSTER_WF_TYPE_VOLATILE) != 0u;
        more = (array || wf_type_is_pointer(t)) && depth + 1u < most;
        if (more)
        {
            t = wf_type_target(eng, t);
            depth += 1u;
        }
    }
    WfOptTypeId type = 0u;
    if (opt != NULL && is_volatile && !wf_ty_is_fn_type(t.word))
    {
        type = wf_opt_type_from_wftype(eng, opt, wf_ty_strip_bitfield(wf_ty_strip_atomic(t.word)));
        type = wf_opt_add_quals(opt, type, quals[depth], BUSTER_WF_OPT_TF_MAY_ALIAS, 0u);
        while (depth > 0u)
        {
            depth -= 1u;
            type = counts[depth] != UINT32_MAX ? wf_opt_make_array(opt, type, counts[depth])
                                               : wf_opt_make_ptr(opt, type, quals[depth], 0u, 0u);
        }
    }
    return type;
}

// The optimizer's type of T if something in it (including a function pointer's return type) is volatile, or else 0.
BUSTER_WF_COLD
static WfOptTypeId wf_opt_volatile_type_cold(WfEngine* eng, WfOptCtx* opt, WfType t)
{
    uint32_t counts[16];
    uint8_t quals[16];
    const uint32_t most = (uint32_t)(sizeof(counts) / sizeof(counts[0]));
    uint32_t depth = 0u;
    bool is_volatile = false;
    bool more = true;
    while (more)
    {
        const bool array = wf_type_is_array(t);
        const WfTypeCode own = array ? 0u : wf_type_own_quals(eng, t.code);
        quals[depth] = (uint8_t)(((own & BUSTER_WF_TYPE_CONST) != 0u ? BUSTER_WF_OPT_Q_CONST : 0u) |
                                 ((own & BUSTER_WF_TYPE_VOLATILE) != 0u ? BUSTER_WF_OPT_Q_VOLATILE : 0u));
        const uint32_t aid = array ? wf_ty_arr_id(t.word) : 0u;
        const uint32_t count = array ? (aid <= eng->arr_count ? eng->arr_info[aid].elem_count : 0u) : UINT32_MAX;
        counts[depth] = array && wf_count_varies(count) ? 0u : count;
        is_volatile |= (own & BUSTER_WF_TYPE_VOLATILE) != 0u;
        more = (array || wf_type_is_pointer(t)) && depth + 1u < most;
        if (more)
        {
            t = wf_type_target(eng, t);
            depth += 1u;
        }
    }
    WfOptTypeId type = 0u;
    if (opt != NULL)
    {
        if (wf_ty_is_fn_type(t.word) && depth > 0u)
        {
            const WfType ret = wf_type_result(eng, t);
            const WfOptTypeId ret_oty = wf_opt_volatile_type_base_cold(eng, opt, ret);
            if (is_volatile || ret_oty != 0u)
            {
                const WfOptTypeId r = ret_oty != 0u
                                          ? ret_oty
                                          : wf_opt_type_from_wftype(eng, opt, wf_ty_strip_bitfield(wf_ty_strip_atomic(ret.word)));
                type = wf_opt_make_func(opt, r, NULL, 0u, false, false);
                if (ret.word == wf_ty_void() && type != 0u && type < opt->type_count)
                {
                    opt->types[type].flags |= BUSTER_WF_OPT_TF_RETURNS_VOID;
                }
            }
        }
        else if (is_volatile && !wf_ty_is_fn_type(t.word))
        {
            type = wf_opt_type_from_wftype(eng, opt, wf_ty_strip_bitfield(wf_ty_strip_atomic(t.word)));
            type = wf_opt_add_quals(opt, type, quals[depth], BUSTER_WF_OPT_TF_MAY_ALIAS, 0u);
        }
        while (type != 0u && depth > 0u)
        {
            depth -= 1u;
            type = counts[depth] != UINT32_MAX ? wf_opt_make_array(opt, type, counts[depth])
                                               : wf_opt_make_ptr(opt, type, quals[depth], 0u, 0u);
        }
    }
    return type;
}

// Restores volatile qualifiers from the engine's WfTypeCode when capture's specifier parser could not see through `__typeof__` or similar.
BUSTER_WF_COLD
static WfOptTypeId wf_opt_refine_ident_volatile_cold(WfEngine* eng, uint32_t ident_id, WfOptTypeId opt_ty, bool force)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && ident_id != 0u && ident_id <= eng->ident_count)
    {
        const WfTypeCode code = wf_ident_code(eng, ident_id);
        const WfBind b = eng->binds[ident_id];
        if (code != 0u && b != 0u)
        {
            const WfType t = wf_type_make(wf_val_type(b), code);
            if (wf_bind_sym_kind(b) == WF_SYM_FUNC)
            {
                if (opt_ty != 0u && opt_ty < opt->type_count && opt->types[opt_ty].kind == WF_OPT_TY_FUNC)
                {
                    const uint32_t osidx = opt->types[opt_ty].target;
                    const WfOptTypeId cur_ret = osidx < opt->fn_sig_count ? opt->fn_sigs[osidx].ret_ty : 0u;
                    if (osidx < opt->fn_sig_count &&
                        (force || cur_ret == 0u || (cur_ret < opt->type_count && (opt->types[cur_ret].meta_flags & 1u) == 0u)))
                    {
                        const WfOptTypeId voty = wf_opt_volatile_type_cold(eng, opt, t);
                        if (voty != 0u)
                        {
                            opt->fn_sigs[osidx].ret_ty = voty;
                        }
                    }
                }
            }
            else if (force || opt_ty == 0u || (opt_ty < opt->type_count && (opt->types[opt_ty].meta_flags & 1u) == 0u))
            {
                const WfOptTypeId voty = wf_opt_volatile_type_cold(eng, opt, t);
                if (voty != 0u)
                {
                    opt_ty = voty;
                }
            }
        }
    }
    return opt_ty;
}

// ---------------------------------------------------------------------------
// 6. Iterative Opt-Only C17 Attribute, Specifier & Declarator Parser (Opt-1.3)
// ---------------------------------------------------------------------------

// Helper: strip optional leading/trailing `__` from GCC attribute name (`__noreturn__` -> `noreturn`).
static inline void wf_opt_strip_attr_name(const uint8_t* s, uint32_t len, const uint8_t** out_s, uint32_t* out_len)
{
    if (len > 4u && s[0] == '_' && s[1] == '_' && s[len - 2u] == '_' && s[len - 1u] == '_')
    {
        *out_s = s + 2u;
        *out_len = len - 4u;
    }
    else
    {
        *out_s = s;
        *out_len = len;
    }
}

// The bits up to and with the first of CLOSE that closes a parenthesis which is open since before, or 0 if none does. DEEPER more were opened
// after that one, and OPEN are the ones here. The Nth closing one is it if N - 1 were opened before it.
static inline uint64_t wf_opt_up_to_closing(uint64_t open, uint64_t close, uint64_t deeper)
{
    uint64_t upto = 0u;
    uint64_t left = close;
    uint64_t closed = 0u;
    while (left != 0u && upto == 0u)
    {
        const uint64_t before = _blsmsk_u64(left);
        upto = (uint64_t)_mm_popcnt_u64(open & before) + deeper == closed ? before : 0u;
        closed += 1u;
        left = _blsr_u64(left);
    }
    return upto;
}

// wf_opt_find_matching_rparen from AT on, where DEEPER more are open.
static __attribute__((noinline, cold)) uint32_t wf_opt_find_far_rparen_cold(const uint8_t* kinds, uint32_t at, uint32_t limit, uint64_t deeper)
{
    const __m512i opening = _mm512_set1_epi8((char)WF_TOK_LPAREN);
    const __m512i closing = _mm512_set1_epi8((char)WF_TOK_RPAREN);
    uint32_t found = limit;
    while (at < limit)
    {
        const __mmask64 live = _bzhi_u64(UINT64_MAX, limit - at < 64u ? limit - at : 64u);
        const __m512i k = _mm512_loadu_si512((const void*)(kinds + at));
        const uint64_t open = _mm512_mask_cmpeq_epi8_mask(live, k, opening);
        const uint64_t close = _mm512_mask_cmpeq_epi8_mask(live, k, closing);
        const uint64_t upto = wf_opt_up_to_closing(open, close, deeper);
        found = upto != 0u ? at + (uint32_t)_mm_popcnt_u64(upto) - 1u : found;
        deeper += (uint64_t)_mm_popcnt_u64(open) - (uint64_t)_mm_popcnt_u64(close);
        at = upto != 0u ? limit : at + 64u;
    }
    return found;
}

// The `)` of the parenthesis that was opened right before P, or LIMIT. The tokens may be read a vector further.
static uint32_t wf_opt_find_matching_rparen(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    uint32_t found = p;
    if (p < limit)
    {
        // Nearly every one is among the first 64.
        const __m512i k = _mm512_loadu_si512((const void*)(kinds + p));
        const uint64_t live = _bzhi_u64(UINT64_MAX, limit - p < 64u ? limit - p : 64u);
        const uint64_t open = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_LPAREN)) & live;
        const uint64_t close = _mm512_cmpeq_epi8_mask(k, _mm512_set1_epi8((char)WF_TOK_RPAREN)) & live;
        if (BUSTER_LIKELY(close != 0u && (open & _blsmsk_u64(close)) == 0u))
        {
            found = p + (uint32_t)_tzcnt_u64(close);
        }
        else
        {
            const uint64_t upto = wf_opt_up_to_closing(open, close, 0u);
            found = upto != 0u
                        ? p + (uint32_t)_mm_popcnt_u64(upto) - 1u
                        : wf_opt_find_far_rparen_cold(kinds, p + 64u, limit,
                                                      (uint64_t)_mm_popcnt_u64(open) - (uint64_t)_mm_popcnt_u64(close));
        }
    }
    return found;
}

static uint32_t wf_opt_find_matching_rbrace(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    uint32_t depth = 1u;
    while (p < limit && depth > 0u)
    {
        if (kinds[p] == WF_TOK_LBRACE)
        {
            depth += 1u;
        }
        else if (kinds[p] == WF_TOK_RBRACE)
        {
            depth -= 1u;
            if (depth == 0u)
            {
                break;
            }
        }
        p += 1u;
    }
    return p;
}

static uint32_t wf_opt_find_matching_rbracket(const uint8_t* kinds, uint32_t p, uint32_t limit)
{
    uint32_t depth = 1u;
    while (p < limit && depth > 0u)
    {
        if (kinds[p] == WF_TOK_LBRACKET)
        {
            depth += 1u;
        }
        else if (kinds[p] == WF_TOK_RBRACKET)
        {
            depth -= 1u;
            if (depth == 0u)
            {
                break;
            }
        }
        p += 1u;
    }
    return p;
}

// Pure leaf constant integer evaluator (literals, enum constants, basic arithmetic) — zero back-edges into lowerer!
static int64_t wf_opt_eval_const_leaf(const WfEngine* eng, uint32_t start, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    int64_t acc = 0;
    uint8_t op = WF_TOK_PLUS;
    uint32_t p = start;
    while (p < end)
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_LPAREN || k == WF_TOK_RPAREN)
        {
            p += 1u;
            continue;
        }
        if (k == WF_TOK_PLUS || k == WF_TOK_MINUS || k == WF_TOK_STAR || k == WF_TOK_SLASH || k == WF_TOK_SHL || k == WF_TOK_SHR)
        {
            op = k;
            p += 1u;
            continue;
        }
        int64_t v = 0;
        bool has_v = false;
        if (k == WF_TOK_INT)
        {
            v = (int64_t)(int32_t)datas[p];
            has_v = true;
        }
        else if (k == WF_TOK_INT64 && datas[p] < eng->i64_count)
        {
            v = (int64_t)eng->i64_pool[datas[p]];
            has_v = true;
        }
        else if (k == WF_TOK_CHAR)
        {
            v = (int64_t)(uint8_t)datas[p];
            has_v = true;
        }
        else if (k == WF_TOK_IDENT && datas[p] < eng->ident_cap)
        {
            const WfBind b = eng->binds[datas[p]];
            if (wf_bind_is_enum_const(b))
            {
                const uint32_t idx = wf_bind_enum_index(b);
                v = idx < eng->enum_const_count ? (int64_t)eng->enum_const_pool[idx] : 0;
                has_v = true;
            }
            else if (wf_bind_is_imm(b))
            {
                v = wf_bind_fast_imm_i64(b);
                has_v = true;
            }
        }
        else if (k == WF_TOK_KW_SIZEOF && p + 2u < end && kinds[p + 1u] == WF_TOK_LPAREN)
        {
            const uint32_t rp = wf_opt_find_matching_rparen(kinds, p + 2u, end);
            const uint8_t tk = kinds[p + 2u];
            if (tk == WF_TOK_KW_CHAR || tk == WF_TOK_KW_BOOL)
            {
                v = 1;
                has_v = true;
            }
            else if (tk == WF_TOK_KW_SHORT)
            {
                v = 2;
                has_v = true;
            }
            else if (tk == WF_TOK_KW_INT || tk == WF_TOK_KW_FLOAT)
            {
                v = 4;
                has_v = true;
            }
            else if (tk == WF_TOK_KW_LONG || tk == WF_TOK_KW_DOUBLE)
            {
                v = 8;
                has_v = true;
            }
            else if (tk == WF_TOK_KW_FLOAT128)
            {
                v = 16;
                has_v = true;
            }
            p = rp < end ? rp : end;
        }
        if (has_v)
        {
            if (op == WF_TOK_PLUS)
            {
                acc += v;
            }
            else if (op == WF_TOK_MINUS)
            {
                acc -= v;
            }
            else if (op == WF_TOK_STAR)
            {
                acc *= v;
            }
            else if (op == WF_TOK_SLASH && v != 0)
            {
                acc /= v;
            }
            else if (op == WF_TOK_SHL && v >= 0 && v < 63)
            {
                acc = (int64_t)((uint64_t)acc << (uint32_t)v);
            }
            else if (op == WF_TOK_SHR && v >= 0 && v < 63)
            {
                acc >>= (uint32_t)v;
            }
            op = WF_TOK_PLUS;
        }
        p += 1u;
    }
    return acc;
}

// Pure leaf string-literal copy from WF_TOK_STR token data (`eng->src` offset of opening `"`) — zero back-edges!
static uint32_t wf_opt_copy_str_lit_leaf(const WfEngine* eng, uint32_t tok_idx, char* dst, uint32_t cap)
{
    uint32_t len = 0u;
    const uint32_t off = eng->tile->data[tok_idx];
    if (off < eng->src_arena_cap && eng->src[off] == '"')
    {
        uint32_t q = off + 1u;
        while (q < eng->src_arena_cap && eng->src[q] != '"' && eng->src[q] != '\0' && len + 1u < cap)
        {
            if (eng->src[q] == '\\' && q + 1u < eng->src_arena_cap)
            {
                q += 1u;
            }
            dst[len++] = (char)eng->src[q++];
        }
        if (cap > 0u)
        {
            dst[len] = '\0';
        }
    }
    return len;
}

// Parse one or more `__attribute__((...))`, `_Noreturn`, `_Alignas(...)`, `_Thread_local` tokens at *pos_io.
static void wf_opt_parse_attrs(WfEngine* eng, uint32_t* pos_io, uint32_t limit, WfOptDeclAttr* attr_io, uint32_t* out_vec_bytes)
{
    WfOptCtx* const opt = eng->opt;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t p = *pos_io;

    while (p < limit)
    {
        const uint8_t k = kinds[p];
        if (k == WF_TOK_KW_EXTENSION)
        {
            p += 1u;
        }
        else if (k == WF_TOK_KW_NORETURN)
        {
            attr_io->flags |= BUSTER_WF_OPT_ATTR_NORETURN;
            p += 1u;
        }
        else if (k == WF_TOK_KW_THREAD_LOCAL)
        {
            attr_io->flags |= BUSTER_WF_OPT_ATTR_TLS;
            p += 1u;
        }
        else if (k == WF_TOK_KW_ALIGNAS)
        {
            p += 1u;
            if (p < limit && kinds[p] == WF_TOK_LPAREN)
            {
                const uint32_t rp = wf_opt_find_matching_rparen(kinds, p + 1u, limit);
                const int64_t av = wf_opt_eval_const_leaf(eng, p + 1u, rp);
                if (av > 0 && av <= 4096)
                {
                    attr_io->flags |= BUSTER_WF_OPT_ATTR_ALIGNED;
                    if ((uint32_t)av > attr_io->align)
                    {
                        attr_io->align = (uint32_t)av;
                    }
                }
                p = rp < limit ? rp + 1u : limit;
            }
        }
        else if (k == WF_TOK_KW_ATTRIBUTE)
        {
            p += 1u;
            if (p < limit && kinds[p] == WF_TOK_LPAREN)
            {
                const uint32_t outer_rp = wf_opt_find_matching_rparen(kinds, p + 1u, limit);
                uint32_t q = p + 1u;
                if (q < outer_rp && kinds[q] == WF_TOK_LPAREN)
                {
                    q += 1u;
                }
                while (q < outer_rp)
                {
                    const uint8_t qk = kinds[q];
                    if (qk == WF_TOK_KW_CONST)
                    {
                        attr_io->flags |= BUSTER_WF_OPT_ATTR_CONST;
                        q += 1u;
                    }
                    else if (qk == WF_TOK_KW_NORETURN)
                    {
                        attr_io->flags |= BUSTER_WF_OPT_ATTR_NORETURN;
                        q += 1u;
                    }
                    else if (qk == WF_TOK_IDENT)
                    {
                        const uint32_t aid = datas[q];
                        const uint8_t* raw = wf_ident_ptr(eng, aid);
                        const uint32_t raw_len = eng->ident_str_len[aid];
                        const uint8_t* nm = raw;
                        uint32_t nlen = raw_len;
                        wf_opt_strip_attr_name(raw, raw_len, &nm, &nlen);
                        q += 1u;
                        uint32_t arg_s = 0u;
                        uint32_t arg_e = 0u;
                        if (q < outer_rp && kinds[q] == WF_TOK_LPAREN)
                        {
                            arg_s = q + 1u;
                            arg_e = wf_opt_find_matching_rparen(kinds, arg_s, outer_rp);
                            q = arg_e < outer_rp ? arg_e + 1u : outer_rp;
                        }
                        if (nlen == 4u && memcmp(nm, "pure", 4u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_PURE;
                        }
                        else if (nlen == 4u && memcmp(nm, "cold", 4u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_COLD;
                        }
                        else if (nlen == 3u && memcmp(nm, "hot", 3u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_HOT;
                        }
                        else if (nlen == 4u && memcmp(nm, "used", 4u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_USED;
                        }
                        else if (nlen == 4u && memcmp(nm, "weak", 4u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_WEAK;
                        }
                        else if (nlen == 5u && memcmp(nm, "const", 5u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_CONST;
                        }
                        else if (nlen == 6u && memcmp(nm, "packed", 6u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_PACKED;
                        }
                        else if (nlen == 6u && memcmp(nm, "target", 6u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_TARGET;
                            if (arg_s < arg_e && kinds[arg_s] == WF_TOK_STR)
                            {
                                char sbuf[256];
                                const uint32_t slen = wf_opt_copy_str_lit_leaf(eng, arg_s, sbuf, (uint32_t)sizeof(sbuf));
                                attr_io->target_off = wf_opt_intern_str(opt, sbuf, slen);
                                attr_io->target_len = (uint16_t)slen;
                            }
                        }
                        else if (nlen == 7u && memcmp(nm, "section", 7u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_SECTION;
                            if (arg_s < arg_e && kinds[arg_s] == WF_TOK_STR)
                            {
                                char sbuf[256];
                                const uint32_t slen = wf_opt_copy_str_lit_leaf(eng, arg_s, sbuf, (uint32_t)sizeof(sbuf));
                                attr_io->section_off = wf_opt_intern_str(opt, sbuf, slen);
                                attr_io->section_len = (uint16_t)slen;
                            }
                        }
                        else if (nlen == 7u && memcmp(nm, "aligned", 7u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_ALIGNED;
                            if (arg_s < arg_e)
                            {
                                const int64_t av = wf_opt_eval_const_leaf(eng, arg_s, arg_e);
                                if (av > 0 && av <= 4096 && (uint32_t)av > attr_io->align)
                                {
                                    attr_io->align = (uint32_t)av;
                                }
                            }
                            else if (attr_io->align < 16u)
                            {
                                attr_io->align = 16u;
                            }
                        }
                        else if (nlen == 8u && memcmp(nm, "noreturn", 8u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_NORETURN;
                        }
                        else if ((nlen == 8u && memcmp(nm, "noinline", 8u) == 0) || (nlen == 5u && memcmp(nm, "noipa", 5u) == 0) || (nlen == 7u && memcmp(nm, "optnone", 7u) == 0))
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_NOINLINE;
                        }
                        else if (nlen == 9u && memcmp(nm, "may_alias", 9u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_MAY_ALIAS;
                        }
                        else if (nlen == 10u && memcmp(nm, "gnu_inline", 10u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_GNU_INLINE;
                        }
                        else if (nlen == 10u && memcmp(nm, "destructor", 10u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_DESTRUCTOR | BUSTER_WF_OPT_ATTR_USED;
                        }
                        else if (nlen == 11u && memcmp(nm, "constructor", 11u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_CONSTRUCTOR | BUSTER_WF_OPT_ATTR_USED;
                        }
                        else if (nlen == 11u && memcmp(nm, "vector_size", 11u) == 0)
                        {
                            if (arg_s < arg_e && out_vec_bytes != NULL)
                            {
                                const int64_t vs = wf_opt_eval_const_leaf(eng, arg_s, arg_e);
                                if (vs > 0 && vs <= (int64_t)BUSTER_WF_MAX_VECTOR)
                                {
                                    *out_vec_bytes = (uint32_t)vs;
                                }
                            }
                        }
                        else if (nlen == 13u && memcmp(nm, "always_inline", 13u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_ALWAYS_INLINE | BUSTER_WF_OPT_ATTR_INLINE;
                        }
                        else if (nlen == 13u && memcmp(nm, "returns_twice", 13u) == 0)
                        {
                            attr_io->flags |= BUSTER_WF_OPT_ATTR_RETURNS_TWICE;
                        }
                    }
                    else
                    {
                        q += 1u;
                    }
                }
                p = outer_rp < limit ? outer_rp + 1u : limit;
            }
        }
        else
        {
            break;
        }
    }
    *pos_io = p;
}

// The vector of BYTES bytes whose lanes are LANE.
BUSTER_WF_COLD
static WfOptTypeId wf_opt_make_vector_cold(WfOptCtx* opt, WfOptTypeId lane, uint8_t quals, uint8_t flags, uint32_t bytes, uint32_t align)
{
    const WfOptType vector = {
        .kind = WF_OPT_TY_VECTOR,
        .quals = quals,
        .flags = flags,
        .target = lane,
        .aux = bytes,
        .align = align,
    };
    return wf_opt_intern_type(opt, vector);
}

// Iterative type-specifier parser preserving exact C17 type, qualifiers (incl. _Atomic / _Atomic(T)), and attributes.
// Note: for _Atomic(type-name), uses a single bounded inline pass (depth <= 2) — zero recursion!
static const uint8_t wf_opt_simple_spec_end_lut[256] = {
    [WF_TOK_STAR] = 1u,
    [WF_TOK_IDENT] = 1u,
    [WF_TOK_COMMA] = 1u,
    [WF_TOK_RPAREN] = 1u,
    [WF_TOK_LBRACKET] = 1u,
    [WF_TOK_SEMI] = 1u,
    [WF_TOK_LPAREN] = 1u,
    [WF_TOK_ASSIGN] = 1u,
    [WF_TOK_COLON] = 1u,
};

// The kind of the type that a set of specifiers names with its keywords (compiler/lower_specifiers.c). A `_Complex` alone is a `_Complex double`.
static uint8_t wf_opt_spec_prim(uint32_t words)
{
    static const uint8_t integers[16] = {
        WF_OPT_TY_CHAR, WF_OPT_TY_SHORT, WF_OPT_TY_INT, WF_OPT_TY_LONG, WF_OPT_TY_UCHAR, WF_OPT_TY_USHORT, WF_OPT_TY_UINT, WF_OPT_TY_ULONG,
        // Those with BUSTER_WF_TYPE_MARK.
        WF_OPT_TY_SCHAR, WF_OPT_TY_SHORT, WF_OPT_TY_LONG, WF_OPT_TY_LLONG, WF_OPT_TY_UCHAR, WF_OPT_TY_USHORT, WF_OPT_TY_ULONG, WF_OPT_TY_ULLONG,
    };
    // The side tables have no binary128 kind: it shares long double's size, alignment and alias class (#5600).
    static const uint8_t floats[4] = { WF_OPT_TY_LDOUBLE, WF_OPT_TY_LDOUBLE, WF_OPT_TY_FLOAT, WF_OPT_TY_DOUBLE };
    const uint32_t mix = words & WF_SPEC_MIX;
    const WfType type = wf_spec_type_of(wf_spec_type_entry(mix == 0u ? (uint32_t)WF_SPEC_DOUBLE : mix));
    const bool marked = (type.code & BUSTER_WF_TYPE_MARK) != 0u;
    uint8_t kind;
    if ((type.word & BUSTER_WF_TY_FLOAT) != 0u)
    {
        kind = marked ? WF_OPT_TY_LDOUBLE : floats[type.word & 3u];
        kind = (uint8_t)(kind + ((words & WF_SPEC_COMPLEX) != 0u ? WF_OPT_TY_COMPLEX_FLOAT - WF_OPT_TY_FLOAT : 0));
    }
    else if (type.word == BUSTER_WF_TY_VOID)
    {
        kind = WF_OPT_TY_VOID;
    }
    else if (wf_ty_is_bool(type.word))
    {
        kind = WF_OPT_TY_BOOL;
    }
    else if (wf_ty_is_i128(type.word))
    {
        kind = (type.word & BUSTER_WF_TY_UNSIGNED) != 0u ? WF_OPT_TY_UINT128 : WF_OPT_TY_INT128;
    }
    else
    {
        kind = integers[(type.word & 7u) | (marked ? 8u : 0u)];
    }
    return kind;
}

// The same for one keyword that is a type by itself.
static const uint8_t wf_opt_plain_prims[256] = {
    [WF_TOK_KW_INT] = WF_OPT_TY_INT,
    [WF_TOK_KW_VOID] = WF_OPT_TY_VOID,
    [WF_TOK_KW_CHAR] = WF_OPT_TY_CHAR,
    [WF_TOK_KW_SHORT] = WF_OPT_TY_SHORT,
    [WF_TOK_KW_LONG] = WF_OPT_TY_LONG,
    [WF_TOK_KW_UNSIGNED] = WF_OPT_TY_UINT,
    [WF_TOK_KW_DOUBLE] = WF_OPT_TY_DOUBLE,
    [WF_TOK_KW_FLOAT128] = WF_OPT_TY_LDOUBLE,
    [WF_TOK_KW_FLOAT] = WF_OPT_TY_FLOAT,
    [WF_TOK_KW_BOOL] = WF_OPT_TY_BOOL,
};

// BUSTER_WF_OPT_Q_*'s qualifiers for the words of a set.
static inline uint8_t wf_opt_spec_quals(uint32_t words)
{
    _Static_assert(WF_SPEC_CONST >> 16 == BUSTER_WF_OPT_Q_CONST && WF_SPEC_VOLATILE >> 16 == BUSTER_WF_OPT_Q_VOLATILE &&
                       WF_SPEC_RESTRICT >> 16 == BUSTER_WF_OPT_Q_RESTRICT && WF_SPEC_ATOMIC >> 16 == BUSTER_WF_OPT_Q_ATOMIC,
                   "both have the qualifiers in one order");
    return (uint8_t)((words >> 16) & 15u);
}

static inline __attribute__((always_inline)) bool wf_opt_tok_ends_simple_spec(uint8_t k)
{
    return wf_opt_simple_spec_end_lut[k] != 0u;
}

// Fast base-type specifier helper handling primitives, typedefs, signed/unsigned/short/long, cached struct/union tags, and trailing const.
static inline __attribute__((always_inline)) WfOptTypeId wf_opt_fast_base_spec(
    const WfEngine* eng, WfOptCtx* opt, const uint8_t* kinds, const uint32_t* datas,
    uint32_t* fp_io, uint32_t limit, uint8_t* fq_io)
{
    WfOptTypeId bty = 0u;
    uint32_t fp = *fp_io;
    if (fp < limit)
    {
        const uint8_t bk = kinds[fp];
        if (bk == WF_TOK_IDENT)
        {
            const uint32_t id = datas[fp];
            if (wf_bind_sym_kind(eng->binds[id]) == WF_SYM_TYPEDEF)
            {
                bty = (id < opt->ident_meta_cap && opt->ident_meta[id].opt_ty != 0u)
                          ? opt->ident_meta[id].opt_ty
                          : wf_opt_type_from_wftype(eng, opt, wf_val_type(eng->binds[id]));
                fp += 1u;
            }
        }
        else if (fp + 1u < limit && wf_opt_plain_prims[bk] != 0u && wf_spec_ends(kinds[fp + 1u]))
        {
            // One keyword, as most lists are.
            bty = opt->prim_ty[wf_opt_plain_prims[bk]];
            fp += 1u;
        }
        else if (wf_spec_is_word(bk))
        {
            const WfSpecRun run = wf_spec_run(kinds + fp, limit - fp);
            const uint32_t words = run.words | ((run.longs & (run.longs - 1u)) != 0u ? WF_SPEC_LONG2 : 0u);
            const uint32_t mix = words & WF_SPEC_MIX;
            if ((words & ~(uint32_t)(WF_SPEC_MIX | WF_SPEC_CONST)) == 0u && wf_spec_type_entry(mix)->mix == mix)
            {
                bty = opt->prim_ty[wf_opt_spec_prim(words)];
                *fq_io |= wf_opt_spec_quals(words);
                fp += run.count;
            }
        }
        else if ((bk == WF_TOK_KW_STRUCT || bk == WF_TOK_KW_UNION) && fp + 1u < limit && kinds[fp + 1u] == WF_TOK_IDENT)
        {
            const uint32_t tag_id = datas[fp + 1u];
            const uint32_t sid = wf_tag_struct_sid(eng, tag_id);
            if (sid != 0u && sid < opt->struct_meta_cap)
            {
                const WfOptStructMeta* const sm = &opt->struct_meta[sid];
                const uint8_t want_u = bk == WF_TOK_KW_UNION ? 1u : 0u;
                if (sm->opt_ty != 0u && sm->tag_id == tag_id && sm->is_union == want_u && sm->align == 0u)
                {
                    bty = sm->opt_ty;
                    fp += 2u;
                }
            }
        }
        if (bty != 0u)
        {
            while (fp < limit && kinds[fp] == WF_TOK_KW_CONST)
            {
                *fq_io |= BUSTER_WF_OPT_Q_CONST;
                fp += 1u;
            }
            *fp_io = fp;
        }
    }
    return bty;
}

// Slow C17 specifier parser (attributes, typedef, _Atomic, enum/struct definitions, typeof, long/short combos).
BUSTER_WF_COLD
static WfOptSpecRes wf_opt_parse_decl_spec_slow_cold(WfEngine* eng, uint32_t* pos_io, uint32_t limit)
{
    WfOptCtx* const opt = eng->opt;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t p = *pos_io;
    WfOptSpecRes res = { 0 };
    WfSpecSet set = { 0 };
    bool have_base = false;
    WfOptTypeId explicit_base = 0u;

    while (p < limit)
    {
        const uint8_t k = kinds[p];
        if (wf_spec_is_word(k))
        {
            wf_spec_take(&set, kinds, &p, limit);
        }
        else if (k == WF_TOK_KW_ATTRIBUTE || k == WF_TOK_KW_ALIGNAS)
        {
            res.seen = true;
            wf_opt_parse_attrs(eng, &p, limit, &res.attr, &res.vec_bytes);
        }
        else if (k == WF_TOK_KW_AUTO && !wf_tok_is_atomic_kw(k, datas[p]))
        {
            set.words |= WF_SPEC_AUTO;
            p += 1u;
        }
        else if (k == WF_TOK_KW_AUTO)
        {
            set.words |= WF_SPEC_ATOMIC;
            p += 1u;
            // Handle C17 `_Atomic(type-name)` specifier form iteratively without recursion.
            if (p < limit && kinds[p] == WF_TOK_LPAREN)
            {
                const uint32_t rp = wf_opt_find_matching_rparen(kinds, p + 1u, limit);
                uint32_t ip = p + 1u;
                WfSpecSet inner_set = { 0 };
                WfOptTypeId inner = 0u;
                while (ip < rp)
                {
                    const uint8_t ik = kinds[ip];
                    if (wf_spec_is_word(ik))
                    {
                        wf_spec_take(&inner_set, kinds, &ip, rp);
                    }
                    else if ((ik == WF_TOK_KW_STRUCT || ik == WF_TOK_KW_UNION) && ip + 1u < rp && kinds[ip + 1u] == WF_TOK_IDENT)
                    {
                        const uint32_t tid = datas[ip + 1u];
                        const uint32_t sid = wf_tag_struct_sid(eng, tid);
                        const WfOptType st = {
                            .kind = ik == WF_TOK_KW_UNION ? WF_OPT_TY_UNION : WF_OPT_TY_STRUCT,
                            .quals = wf_opt_spec_quals(inner_set.words),
                            .flags = 0u,
                            .meta_flags = 0u,
                            .target = sid,
                            .aux = tid,
                            .tbaa_class = 0u,
                            .align = 0u,
                        };
                        inner = wf_opt_intern_type(opt, st);
                        ip += 2u;
                    }
                    else if (ik == WF_TOK_IDENT && inner == 0u && wf_bind_sym_kind(eng->binds[datas[ip]]) == WF_SYM_TYPEDEF)
                    {
                        const uint32_t tdid = datas[ip];
                        inner = (tdid < opt->ident_meta_cap && opt->ident_meta[tdid].opt_ty != 0u)
                                    ? opt->ident_meta[tdid].opt_ty
                                    : wf_opt_type_from_wftype(eng, opt, wf_val_type(eng->binds[tdid]));
                        ip += 1u;
                    }
                    else
                    {
                        break;
                    }
                }
                wf_spec_set_end(&inner_set);
                const uint8_t i_quals = wf_opt_spec_quals(inner_set.words);
                if (inner == 0u)
                {
                    inner = wf_opt_make_prim(opt, wf_opt_spec_prim(inner_set.words), i_quals, 0u, 0u);
                }
                else if (i_quals != 0u)
                {
                    inner = wf_opt_add_quals(opt, inner, i_quals, 0u, 0u);
                }
                while (ip < rp)
                {
                    if (kinds[ip] == WF_TOK_STAR)
                    {
                        uint8_t pq = 0u;
                        ip += 1u;
                        while (ip < rp && (kinds[ip] == WF_TOK_KW_CONST || kinds[ip] == WF_TOK_KW_VOLATILE || kinds[ip] == WF_TOK_KW_RESTRICT))
                        {
                            if (kinds[ip] == WF_TOK_KW_CONST)
                            {
                                pq |= BUSTER_WF_OPT_Q_CONST;
                            }
                            else if (kinds[ip] == WF_TOK_KW_VOLATILE)
                            {
                                pq |= BUSTER_WF_OPT_Q_VOLATILE;
                            }
                            else
                            {
                                pq |= BUSTER_WF_OPT_Q_RESTRICT;
                            }
                            ip += 1u;
                        }
                        inner = wf_opt_make_ptr(opt, inner, pq, 0u, 0u);
                    }
                    else
                    {
                        ip += 1u;
                    }
                }
                explicit_base = wf_opt_add_quals(opt, inner, BUSTER_WF_OPT_Q_ATOMIC, 0u, 0u);
                have_base = true;
                p = rp < limit ? rp + 1u : limit;
            }
        }
        else if (k == WF_TOK_KW_ENUM)
        {
            res.seen = true;
            p += 1u;
            uint32_t tag_id = 0u;
            p = wf_enum_tag(kinds, p, limit);
            if (p < limit && kinds[p] == WF_TOK_IDENT)
            {
                tag_id = datas[p++];
            }
            if (p < limit && kinds[p] == WF_TOK_LBRACE)
            {
                const uint32_t rb = wf_opt_find_matching_rbrace(kinds, p + 1u, limit);
                p = rb < limit ? rb + 1u : limit;
                if (BUSTER_UNLIKELY(p < limit && kinds[p] == WF_TOK_KW_ATTRIBUTE))
                {
                    WfOptDeclAttr own;
                    memset(&own, 0, sizeof(own));
                    wf_opt_parse_attrs(eng, &p, limit, &own, NULL);
                    res.attr.flags |= own.flags & ~(uint32_t)(BUSTER_WF_OPT_ATTR_PACKED | BUSTER_WF_OPT_ATTR_ALIGNED);
                }
            }
            const WfOptType et = {
                .kind = WF_OPT_TY_ENUM,
                .quals = 0u,
                .flags = 0u,
                .meta_flags = 0u,
                .target = opt->next_enum_id++,
                .aux = tag_id,
                .tbaa_class = BUSTER_WF_TBAA_INT,
                .align = 0u,
            };
            explicit_base = wf_opt_intern_type(opt, et);
            have_base = true;
        }
        else if (k == WF_TOK_KW_STRUCT || k == WF_TOK_KW_UNION)
        {
            const bool is_u = (k == WF_TOK_KW_UNION);
            res.seen = true;
            p += 1u;
            WfOptDeclAttr sattr;
            memset(&sattr, 0, sizeof(sattr));
            if (p < limit && (kinds[p] == WF_TOK_KW_ATTRIBUTE || kinds[p] == WF_TOK_KW_ALIGNAS))
            {
                wf_opt_parse_attrs(eng, &p, limit, &sattr, NULL);
            }
            uint32_t tag_id = 0u;
            uint32_t sid = 0u;
            if (p < limit && kinds[p] == WF_TOK_IDENT)
            {
                tag_id = datas[p++];
                sid = wf_tag_struct_sid(eng, tag_id);
            }
            if (p < limit && (kinds[p] == WF_TOK_KW_ATTRIBUTE || kinds[p] == WF_TOK_KW_ALIGNAS))
            {
                wf_opt_parse_attrs(eng, &p, limit, &sattr, NULL);
            }
            if (p < limit && kinds[p] == WF_TOK_LBRACE)
            {
                const uint32_t rb = wf_opt_find_matching_rbrace(kinds, p + 1u, limit);
                p = rb < limit ? rb + 1u : limit;
                if (p < limit && (kinds[p] == WF_TOK_KW_ATTRIBUTE || kinds[p] == WF_TOK_KW_ALIGNAS))
                {
                    wf_opt_parse_attrs(eng, &p, limit, &sattr, NULL);
                }
            }
            uint8_t sflags = 0u;
            if ((sattr.flags & BUSTER_WF_OPT_ATTR_MAY_ALIAS) != 0u)
            {
                sflags |= BUSTER_WF_OPT_TF_MAY_ALIAS;
            }
            if ((sattr.flags & BUSTER_WF_OPT_ATTR_PACKED) != 0u)
            {
                sflags |= BUSTER_WF_OPT_TF_PACKED;
            }
            if (sid != 0u && sid < opt->struct_meta_cap)
            {
                if (tag_id != 0u)
                {
                    opt->struct_meta[sid].tag_id = tag_id;
                }
                opt->struct_meta[sid].is_union = is_u ? 1u : 0u;
                opt->struct_meta[sid].attr_flags |= sattr.flags;
                if ((sattr.flags & BUSTER_WF_OPT_ATTR_PACKED) != 0u)
                {
                    opt->struct_meta[sid].is_packed = 1u;
                }
                if (sattr.align > opt->struct_meta[sid].align)
                {
                    opt->struct_meta[sid].align = (uint16_t)sattr.align;
                }
                if ((opt->struct_meta[sid].attr_flags & BUSTER_WF_OPT_ATTR_MAY_ALIAS) != 0u)
                {
                    sflags |= BUSTER_WF_OPT_TF_MAY_ALIAS;
                }
                if (opt->struct_meta[sid].is_packed != 0u)
                {
                    sflags |= BUSTER_WF_OPT_TF_PACKED;
                }
            }
            const WfOptType st = {
                .kind = is_u ? WF_OPT_TY_UNION : WF_OPT_TY_STRUCT,
                .quals = 0u,
                .flags = sflags,
                .meta_flags = 0u,
                .target = sid,
                .aux = tag_id,
                .tbaa_class = 0u,
                .align = sattr.align,
            };
            explicit_base = wf_opt_intern_type(opt, st);
            if (sid != 0u && sid < opt->struct_meta_cap)
            {
                opt->struct_meta[sid].opt_ty = explicit_base;
                opt->struct_meta[sid].tbaa_class = opt->types[explicit_base].tbaa_class;
            }
            res.attr.flags |= sattr.flags & (BUSTER_WF_OPT_ATTR_PACKED | BUSTER_WF_OPT_ATTR_MAY_ALIAS | BUSTER_WF_OPT_ATTR_ALIGNED);
            if (sattr.align > res.attr.align)
            {
                res.attr.align = sattr.align;
            }
            have_base = true;
        }
        else if (k == WF_TOK_KW_TYPEOF)
        {
            res.seen = true;
            res.has_typeof = true;
            p += 1u;
            if (p < limit && kinds[p] == WF_TOK_LPAREN)
            {
                const uint32_t rp = wf_opt_find_matching_rparen(kinds, p + 1u, limit);
                if (p + 2u == rp && kinds[p + 1u] == WF_TOK_IDENT && datas[p + 1u] < opt->ident_meta_cap &&
                    opt->ident_meta[datas[p + 1u]].opt_ty != 0u)
                {
                    explicit_base = opt->ident_meta[datas[p + 1u]].opt_ty;
                }
                else
                {
                    explicit_base = wf_opt_make_prim(opt, WF_OPT_TY_INT, 0u, 0u, 0u);
                }
                have_base = true;
                p = rp < limit ? rp + 1u : limit;
            }
        }
        else if (k == WF_TOK_IDENT && !have_base && (set.words & (WF_SPEC_MIX | WF_SPEC_COMPLEX)) == 0u)
        {
            const uint32_t tdid = datas[p];
            const WfBind b = eng->binds[tdid];
            if (wf_bind_sym_kind(b) == WF_SYM_TYPEDEF)
            {
                explicit_base = (tdid < opt->ident_meta_cap && opt->ident_meta[tdid].opt_ty != 0u)
                                    ? opt->ident_meta[tdid].opt_ty
                                    : wf_opt_type_from_wftype(eng, opt, wf_val_type(b));
                have_base = true;
                res.seen = true;
                p += 1u;
            }
            else
            {
                break;
            }
        }
        else
        {
            break;
        }
    }

    wf_spec_set_end(&set);
    const uint8_t quals = wf_opt_spec_quals(set.words);
    res.seen = res.seen || (set.words & ~(uint32_t)WF_SPEC_EXTENSION) != 0u;
    res.is_typedef = (set.words & WF_SPEC_TYPEDEF) != 0u;
    res.attr.flags |= ((set.words & WF_SPEC_STATIC) != 0u ? BUSTER_WF_OPT_ATTR_STATIC : 0u) | ((set.words & WF_SPEC_EXTERN) != 0u ? BUSTER_WF_OPT_ATTR_EXTERN : 0u) |
                      ((set.words & WF_SPEC_INLINE) != 0u ? BUSTER_WF_OPT_ATTR_INLINE : 0u) | ((set.words & WF_SPEC_NORETURN) != 0u ? BUSTER_WF_OPT_ATTR_NORETURN : 0u) |
                      ((set.words & WF_SPEC_THREAD_LOCAL) != 0u ? BUSTER_WF_OPT_ATTR_TLS : 0u);
    if (res.seen)
    {
        uint8_t tflags = 0u;
        if ((res.attr.flags & BUSTER_WF_OPT_ATTR_MAY_ALIAS) != 0u)
        {
            tflags |= BUSTER_WF_OPT_TF_MAY_ALIAS;
        }
        if ((res.attr.flags & BUSTER_WF_OPT_ATTR_PACKED) != 0u)
        {
            tflags |= BUSTER_WF_OPT_TF_PACKED;
        }
        if (have_base && explicit_base != 0u)
        {
            res.base_ty = wf_opt_add_quals(opt, explicit_base, quals, tflags, res.attr.align);
        }
        else
        {
            // A list without a type is `int`'s: the engine has refused it, unless it declares nothing.
            const bool typed = (set.words & (WF_SPEC_MIX | WF_SPEC_COMPLEX)) != 0u;
            const uint8_t pk = typed ? wf_opt_spec_prim(set.words) : (uint8_t)WF_OPT_TY_INT;
            res.base_ty = wf_opt_make_prim(opt, pk, quals, tflags, res.attr.align);
        }
        if (res.vec_bytes != 0u && res.base_ty != 0u)
        {
            res.base_ty = wf_opt_make_vector_cold(opt, res.base_ty, quals, tflags, res.vec_bytes, res.attr.align);
        }
    }
    *pos_io = p;
    return res;
}

// Fast 1-pass specifier shortcut (~95% of all C declarations, parameters & struct fields).
static WfOptSpecRes wf_opt_parse_decl_spec(WfEngine* eng, uint32_t* pos_io, uint32_t limit)
{
    WfOptCtx* const opt = eng->opt;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t p = *pos_io;

    WfOptSpecRes res = { 0 };
    bool fast_done = false;
    if (p < limit)
    {
        uint32_t fp = p;
        uint8_t fq = 0u;
        uint32_t ff = 0u;
        while (fp < limit)
        {
            const uint8_t fk = kinds[fp];
            if (fk == WF_TOK_KW_CONST)
            {
                fq |= BUSTER_WF_OPT_Q_CONST;
                fp += 1u;
            }
            else if (fk == WF_TOK_KW_STATIC)
            {
                ff |= BUSTER_WF_OPT_ATTR_STATIC;
                fp += 1u;
            }
            else if (fk == WF_TOK_KW_EXTERN)
            {
                ff |= BUSTER_WF_OPT_ATTR_EXTERN;
                fp += 1u;
            }
            else if (fk == WF_TOK_KW_INLINE)
            {
                ff |= BUSTER_WF_OPT_ATTR_INLINE;
                fp += 1u;
            }
            else
            {
                break;
            }
        }
        WfOptTypeId bty = wf_opt_fast_base_spec(eng, opt, kinds, datas, &fp, limit, &fq);
        if (bty != 0u)
        {
            const uint8_t nk = fp < limit ? kinds[fp] : WF_TOK_SEMI;
            const bool next_ok = wf_opt_tok_ends_simple_spec(nk);
            if (next_ok)
            {
                if (fq != 0u)
                {
                    bty = wf_opt_add_quals(opt, bty, fq, 0u, 0u);
                }
                res.base_ty = bty;
                res.attr.flags = ff;
                res.seen = true;
                p = fp;
                fast_done = true;
            }
        }
    }
    if (BUSTER_UNLIKELY(!fast_done))
    {
        res = wf_opt_parse_decl_spec_slow_cold(eng, &p, limit);
    }
    *pos_io = p;
    return res;
}

typedef struct WfOptParamList WfOptParamList;
struct WfOptParamList
{
    WfOptTypeId tys[BUSTER_WF_MAX_PARAMS];
    uint32_t ids[BUSTER_WF_MAX_PARAMS];
    uint32_t nparams;
    bool is_variadic;
    bool is_kr;
    bool has_typeof;
};

// Parse one bracket `[ ... ]` inside a declarator, preserving C17 `[static N]` + inner qualifiers.
static void wf_opt_parse_bracket(
    WfEngine* eng, uint32_t* pos_io, uint32_t limit,
    uint32_t* out_dim, bool* out_is_static, uint8_t* out_quals)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t p = *pos_io;
    bool is_static = false;
    uint8_t bq = 0u;
    uint32_t dim = 0u;

    if (p < limit && kinds[p] == WF_TOK_LBRACKET)
    {
        const uint32_t rb = wf_opt_find_matching_rbracket(kinds, p + 1u, limit);
        uint32_t q = p + 1u;
        while (q < rb && (kinds[q] == WF_TOK_KW_STATIC || kinds[q] == WF_TOK_KW_CONST ||
                          kinds[q] == WF_TOK_KW_VOLATILE || kinds[q] == WF_TOK_KW_RESTRICT))
        {
            if (kinds[q] == WF_TOK_KW_STATIC)
            {
                is_static = true;
            }
            else if (kinds[q] == WF_TOK_KW_CONST)
            {
                bq |= BUSTER_WF_OPT_Q_CONST;
            }
            else if (kinds[q] == WF_TOK_KW_VOLATILE)
            {
                bq |= BUSTER_WF_OPT_Q_VOLATILE;
            }
            else if (kinds[q] == WF_TOK_KW_RESTRICT)
            {
                bq |= BUSTER_WF_OPT_Q_RESTRICT;
            }
            q += 1u;
        }
        if (q < rb && kinds[q] == WF_TOK_STAR)
        {
            dim = 0u;
        }
        else if (q < rb)
        {
            const int64_t dv = wf_opt_eval_const_leaf(eng, q, rb);
            if (dv > 0 && dv <= (int64_t)UINT32_MAX)
            {
                dim = (uint32_t)dv;
            }
        }
        p = rb < limit ? rb + 1u : limit;
    }
    *pos_io = p;
    *out_dim = dim;
    *out_is_static = is_static;
    *out_quals = bq;
}

// Whether the `(` at LP begins a parameter list, `()` included, and not a declarator in parentheses: `int (T)` with a typedef
// name T is a function that takes a T, and `int (x)` an int (C17 6.7.6.3p11).
static bool wf_opt_opens_params(WfEngine* eng, uint32_t lp, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t q = lp + 1u;
    bool opens = q >= end || kinds[q] == WF_TOK_RPAREN || kinds[q] == WF_TOK_DOT;
    if (!opens && kinds[q] != WF_TOK_STAR && kinds[q] != WF_TOK_LPAREN)
    {
        opens = wf_opt_parse_decl_spec(eng, &q, end).seen;
    }
    return opens;
}

// Reads the qualifiers after a `*`, from *IO on.
static uint8_t wf_opt_parse_ptr_quals(const WfEngine* eng, uint32_t* io, uint32_t end)
{
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t q = *io;
    uint8_t quals = 0u;
    while (q < end && (kinds[q] == WF_TOK_KW_CONST || kinds[q] == WF_TOK_KW_VOLATILE || kinds[q] == WF_TOK_KW_RESTRICT ||
                       wf_opt_is_atomic_tok(eng, kinds[q], datas[q])))
    {
        quals |= kinds[q] == WF_TOK_KW_CONST      ? BUSTER_WF_OPT_Q_CONST
                 : kinds[q] == WF_TOK_KW_VOLATILE ? BUSTER_WF_OPT_Q_VOLATILE
                 : kinds[q] == WF_TOK_KW_RESTRICT ? BUSTER_WF_OPT_Q_RESTRICT
                                                  : BUSTER_WF_OPT_Q_ATOMIC;
        q += 1u;
    }
    *io = q;
    return quals;
}

// The type of a function that returns RET_TY and whose parameters are [LO, HI), for a function or a pointer to one that is a
// parameter itself. Its own parameters' declarators aren't followed further down: one with a function, an array or a pointer
// in parentheses is known to be a pointer, and to what isn't.
static WfOptTypeId wf_opt_parse_inner_params(WfEngine* eng, uint32_t lo, uint32_t hi, WfOptTypeId ret_ty)
{
    WfOptCtx* const opt = eng->opt;
    const uint8_t* const kinds = eng->tile->kind;
    WfOptTypeId tys[BUSTER_WF_MAX_PARAMS];
    uint32_t count = 0u;
    bool is_variadic = false;
    const bool is_void = lo + 1u == hi && kinds[lo] == WF_TOK_KW_VOID;
    uint32_t at = is_void ? hi : lo;
    while (at < hi)
    {
        uint32_t end = at;
        uint32_t depth = 0u;
        while (end < hi && (depth != 0u || kinds[end] != WF_TOK_COMMA))
        {
            const bool opens = kinds[end] == WF_TOK_LPAREN || kinds[end] == WF_TOK_LBRACKET;
            const bool closes = kinds[end] == WF_TOK_RPAREN || kinds[end] == WF_TOK_RBRACKET;
            depth = opens ? depth + 1u : closes && depth != 0u ? depth - 1u : depth;
            end += 1u;
        }
        if (at + 2u < end && kinds[at] == WF_TOK_DOT && kinds[at + 1u] == WF_TOK_DOT)
        {
            is_variadic = true;
        }
        else
        {
            uint32_t q = at;
            const WfOptSpecRes spec = wf_opt_parse_decl_spec(eng, &q, end);
            WfOptTypeId ty = spec.seen ? spec.base_ty : wf_opt_make_prim(opt, WF_OPT_TY_INT, 0u, 0u, 0u);
            while (q < end && (kinds[q] == WF_TOK_STAR || kinds[q] == WF_TOK_KW_CONST || kinds[q] == WF_TOK_KW_VOLATILE || kinds[q] == WF_TOK_KW_RESTRICT))
            {
                const bool star = kinds[q] == WF_TOK_STAR;
                q += 1u;
                ty = star ? wf_opt_make_ptr(opt, ty, wf_opt_parse_ptr_quals(eng, &q, end), 0u, 0u) : ty;
            }
            q += q < end && kinds[q] == WF_TOK_IDENT ? 1u : 0u;
            // `(x)` and `((x))` are the name alone.
            uint32_t after = q;
            while (after < end && kinds[after] == WF_TOK_LPAREN)
            {
                after += 1u;
            }
            after += after < end && kinds[after] == WF_TOK_IDENT ? 1u : 0u;
            while (after < end && kinds[after] == WF_TOK_RPAREN)
            {
                after += 1u;
            }
            const bool name_only = (after == end || kinds[after] == WF_TOK_KW_ATTRIBUTE) && !wf_opt_opens_params(eng, q, end);
            if (q < end && kinds[q] == WF_TOK_LBRACKET)
            {
                ty = wf_opt_make_ptr(opt, ty, 0u, BUSTER_WF_OPT_TF_DECAYED_PARAM, 0u);
            }
            else if (q < end && kinds[q] == WF_TOK_LPAREN && !name_only)
            {
                ty = wf_opt_make_ptr(opt, wf_opt_make_func(opt, ty, NULL, 0u, false, true), 0u, 0u, 0u);
            }
            if (count < BUSTER_WF_MAX_PARAMS)
            {
                tys[count] = ty;
                count += 1u;
            }
        }
        at = end < hi ? end + 1u : hi;
    }
    return wf_opt_make_func(opt, ret_ty, tys, count, is_variadic, lo >= hi);
}

// The type of a parameter whose specifiers and first stars give BASE, with the rest of its declarator in [LO, HI), and its name
// in *PID. A declarator in parentheses is a layer of its own, and the type is built from the outermost layer in: `int (*(a[2]))(int)`
// is an array of pointers to functions. Then an array becomes a pointer to its element, with the extent of `[static N]`, and a
// function a pointer to it (C17 6.7.6.3p7-8).
BUSTER_WF_COLD
static WfOptTypeId wf_opt_param_declarator(WfEngine* eng, uint32_t lo, uint32_t hi, WfOptTypeId base, uint32_t* pid)
{
    typedef struct WfOptParamLayer WfOptParamLayer;
    struct WfOptParamLayer
    {
        uint8_t stars[16];
        uint32_t star_count;
        uint32_t suffix;
        uint32_t end;
    };
    WfOptCtx* const opt = eng->opt;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    WfOptParamLayer layers[8];
    uint32_t count = 0u;
    uint32_t at = lo;
    uint32_t end = hi;
    bool inner = true;
    while (inner && count < 8u)
    {
        WfOptParamLayer* const layer = &layers[count];
        layer->star_count = 0u;
        while (at < end && kinds[at] == WF_TOK_STAR)
        {
            at += 1u;
            const uint8_t quals = wf_opt_parse_ptr_quals(eng, &at, end);
            if (layer->star_count < sizeof(layer->stars))
            {
                layer->stars[layer->star_count] = quals;
                layer->star_count += 1u;
            }
        }
        inner = at < end && kinds[at] == WF_TOK_LPAREN && !wf_opt_opens_params(eng, at, end);
        if (inner)
        {
            const uint32_t rp = wf_opt_find_matching_rparen(kinds, at + 1u, end);
            layer->suffix = rp < end ? rp + 1u : end;
            layer->end = end;
            at += 1u;
            end = rp;
        }
        else
        {
            if (at < end && kinds[at] == WF_TOK_IDENT)
            {
                *pid = datas[at];
                at += 1u;
            }
            layer->suffix = at;
            layer->end = end;
        }
        count += 1u;
    }

    // An array's first dimension waits, as FIRST, until it is known whether the array is the parameter itself.
    WfOptTypeId ty = base;
    bool is_array = false;
    bool is_func = false;
    bool first_static = false;
    uint8_t first_quals = 0u;
    uint32_t first = 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const WfOptParamLayer* const layer = &layers[i];
        uint32_t q = layer->suffix;
        const bool array = q < layer->end && kinds[q] == WF_TOK_LBRACKET;
        const bool func = q < layer->end && kinds[q] == WF_TOK_LPAREN;
        if (is_array && (layer->star_count != 0u || array || func))
        {
            ty = wf_opt_make_array(opt, ty, first);
            is_array = false;
        }
        is_func = is_func && layer->star_count == 0u && !array && !func;
        for (uint32_t k = 0u; k < layer->star_count; k += 1u)
        {
            ty = wf_opt_make_ptr(opt, ty, layer->stars[k], 0u, 0u);
        }
        if (array)
        {
            uint32_t dims[BUSTER_WF_MAX_DIMS];
            uint32_t dim_count = 0u;
            while (q < layer->end && kinds[q] == WF_TOK_LBRACKET)
            {
                uint32_t dim = 0u;
                bool is_static = false;
                uint8_t quals = 0u;
                wf_opt_parse_bracket(eng, &q, layer->end, &dim, &is_static, &quals);
                first_static = dim_count == 0u ? is_static : first_static;
                first_quals = dim_count == 0u ? quals : first_quals;
                if (dim_count < BUSTER_WF_MAX_DIMS) // -O0's reader refuses one more where something names the function (#6078)
                {
                    dims[dim_count] = dim;
                    dim_count += 1u;
                }
            }
            for (uint32_t k = dim_count; k > 1u; k -= 1u)
            {
                ty = wf_opt_make_array(opt, ty, dims[k - 1u]);
            }
            first = dims[0];
            is_array = true;
        }
        else if (func)
        {
            ty = wf_opt_parse_inner_params(eng, q + 1u, wf_opt_find_matching_rparen(kinds, q + 1u, layer->end), ty);
            is_func = true;
        }
    }
    if (is_array)
    {
        const bool extent = first_static && first > 0u;
        ty = wf_opt_make_ptr(opt, ty, first_quals, extent ? BUSTER_WF_OPT_TF_STATIC_EXTENT : BUSTER_WF_OPT_TF_DECAYED_PARAM, extent ? first : 0u);
    }
    else if (is_func)
    {
        ty = wf_opt_make_ptr(opt, ty, 0u, 0u, 0u);
    }
    return ty;
}

// General C17 parameter path (qualifiers, arrays/T[static N], fn-ptrs, structs, enums, _Atomic, variadic, K&R).
BUSTER_WF_COLD
static uint32_t wf_opt_parse_param_slow_cold(WfEngine* eng, uint32_t p, uint32_t pe, WfOptParamList* out)
{
    WfOptCtx* const opt = eng->opt;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    uint32_t seg_end = p;
    uint32_t pd = 0u;
    uint32_t bd = 0u;
    while (seg_end < pe)
    {
        const uint8_t k = kinds[seg_end];
        if (k == WF_TOK_LPAREN)
        {
            pd += 1u;
        }
        else if (k == WF_TOK_RPAREN && pd > 0u)
        {
            pd -= 1u;
        }
        else if (k == WF_TOK_LBRACKET)
        {
            bd += 1u;
        }
        else if (k == WF_TOK_RBRACKET && bd > 0u)
        {
            bd -= 1u;
        }
        else if (k == WF_TOK_COMMA && pd == 0u && bd == 0u)
        {
            break;
        }
        seg_end += 1u;
    }
    uint32_t next_p = seg_end < pe ? seg_end + 1u : pe;
    if (p + 2u < seg_end && kinds[p] == WF_TOK_DOT && kinds[p + 1u] == WF_TOK_DOT && kinds[p + 2u] == WF_TOK_DOT)
    {
        out->is_variadic = true;
        next_p = pe;
    }
    else
    {
        uint32_t q = p;
        const WfOptSpecRes sp = wf_opt_parse_decl_spec(eng, &q, seg_end);
        out->has_typeof = out->has_typeof || sp.has_typeof;
        if (!sp.seen)
        {
            // K&R identifier-only parameter list.
            if (q < seg_end && kinds[q] == WF_TOK_IDENT && out->nparams < BUSTER_WF_MAX_PARAMS)
            {
                out->is_kr = true;
                out->ids[out->nparams] = datas[q];
                out->tys[out->nparams] = wf_opt_make_prim(opt, WF_OPT_TY_INT, 0u, 0u, 0u);
                out->nparams += 1u;
            }
        }
        else
        {
            WfOptTypeId pty = sp.base_ty;
            // Consume pointer stars + per-level qualifiers.
            while (q < seg_end && (kinds[q] == WF_TOK_STAR || kinds[q] == WF_TOK_KW_CONST ||
                                   kinds[q] == WF_TOK_KW_VOLATILE || kinds[q] == WF_TOK_KW_RESTRICT ||
                                   wf_opt_is_atomic_tok(eng, kinds[q], datas[q])))
            {
                if (kinds[q] == WF_TOK_STAR)
                {
                    uint8_t pq = 0u;
                    q += 1u;
                    while (q < seg_end && (kinds[q] == WF_TOK_KW_CONST || kinds[q] == WF_TOK_KW_VOLATILE ||
                                           kinds[q] == WF_TOK_KW_RESTRICT || wf_opt_is_atomic_tok(eng, kinds[q], datas[q])))
                    {
                        if (kinds[q] == WF_TOK_KW_CONST)
                        {
                            pq |= BUSTER_WF_OPT_Q_CONST;
                        }
                        else if (kinds[q] == WF_TOK_KW_RESTRICT)
                        {
                            pq |= BUSTER_WF_OPT_Q_RESTRICT;
                        }
                        else if (wf_opt_is_atomic_tok(eng, kinds[q], datas[q]))
                        {
                            pq |= BUSTER_WF_OPT_Q_ATOMIC;
                        }
                        else
                        {
                            pq |= BUSTER_WF_OPT_Q_VOLATILE;
                        }
                        q += 1u;
                    }
                    pty = wf_opt_make_ptr(opt, pty, pq, 0u, 0u);
                }
                else
                {
                    q += 1u;
                }
            }
            uint32_t pid = 0u;
            pty = wf_opt_param_declarator(eng, q, seg_end, pty, &pid);

            if (out->nparams < BUSTER_WF_MAX_PARAMS)
            {
                out->ids[out->nparams] = pid;
                out->tys[out->nparams] = pty;
                out->nparams += 1u;
            }
        }
    }
    return next_p;
}

// Non-recursive parameter-list parser for function definitions, prototypes, and function pointers.
// Handles nested function-pointer parameters via explicit bracket/paren slicing (zero recursion!).
static void wf_opt_parse_param_list_flat(WfEngine* eng, uint32_t ps, uint32_t pe, WfOptParamList* out)
{
    WfOptCtx* const opt = eng->opt;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    out->nparams = 0u;
    out->is_variadic = false;
    out->is_kr = false;
    out->has_typeof = false;

    if (ps >= pe)
    {
        out->is_kr = true;
    }
    else if (ps + 1u == pe && kinds[ps] == WF_TOK_KW_VOID)
    {
        out->nparams = 0u;
    }
    else
    {
        uint32_t p = ps;
        while (p < pe)
        {
            // Ultra-fast 1-pass shortcut for common `[const] <prim|typedef|unsigned|struct tag> [* [quals] ...] [ident] (, | end)`.
            uint32_t fp = p;
            uint8_t fq = 0u;
            while (fp < pe && kinds[fp] == WF_TOK_KW_CONST)
            {
                fq |= BUSTER_WF_OPT_Q_CONST;
                fp += 1u;
            }
            WfOptTypeId pty = wf_opt_fast_base_spec(eng, opt, kinds, datas, &fp, pe, &fq);
            if (pty != 0u)
            {
                if (fq != 0u)
                {
                    pty = wf_opt_add_quals(opt, pty, fq, 0u, 0u);
                }
                while (fp < pe && kinds[fp] == WF_TOK_STAR)
                {
                    fp += 1u;
                    uint8_t pq = 0u;
                    while (fp < pe && (kinds[fp] == WF_TOK_KW_CONST || kinds[fp] == WF_TOK_KW_VOLATILE ||
                                       kinds[fp] == WF_TOK_KW_RESTRICT))
                    {
                        pq |= kinds[fp] == WF_TOK_KW_CONST
                                  ? BUSTER_WF_OPT_Q_CONST
                                  : (kinds[fp] == WF_TOK_KW_RESTRICT ? BUSTER_WF_OPT_Q_RESTRICT
                                                                     : BUSTER_WF_OPT_Q_VOLATILE);
                        fp += 1u;
                    }
                    if (fp < pe && wf_opt_is_atomic_tok(eng, kinds[fp], datas[fp]))
                    {
                        pty = 0u;
                        break;
                    }
                    pty = wf_opt_make_ptr(opt, pty, pq, 0u, 0u);
                }
                if (pty != 0u)
                {
                    uint32_t pid = 0u;
                    if (fp < pe && kinds[fp] == WF_TOK_IDENT && !wf_opt_is_atomic_tok(eng, kinds[fp], datas[fp]))
                    {
                        pid = datas[fp++];
                    }
                    if (fp == pe || kinds[fp] == WF_TOK_COMMA)
                    {
                        if (out->nparams < BUSTER_WF_MAX_PARAMS)
                        {
                            out->ids[out->nparams] = pid;
                            out->tys[out->nparams] = pty;
                            out->nparams += 1u;
                        }
                        p = fp < pe ? fp + 1u : pe;
                        continue;
                    }
                }
            }
            p = wf_opt_parse_param_slow_cold(eng, p, pe, out);
        }
    }
}

typedef struct WfOptDeclParsed WfOptDeclParsed;
struct WfOptDeclParsed
{
    uint32_t name_id;
    WfOptTypeId full_ty;
    WfOptTypeId ret_ty;
    WfOptDeclAttr attr;
    WfOptParamList params;
    bool is_func;
    bool is_typedef;
    bool has_typeof;
    bool ok;
};

// Outlined iterative layer-stack parser for grouped/array/attributed declarators (keeps hot frame tiny).
BUSTER_WF_COLD
static void wf_opt_parse_declarator_slow_cold(
    WfEngine* eng, const WfOptSpecRes* sp, uint32_t decl_lo, uint32_t limit, WfOptDeclParsed* out)
{
    WfOptCtx* const opt = eng->opt;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    typedef struct WfOptLayer WfOptLayer;
    struct WfOptLayer
    {
        uint32_t ptr_count;
        uint8_t ptr_quals[16];
        uint32_t suffix_start;
        uint32_t suffix_end;
    };
    WfOptLayer layers[8];
    uint32_t nlayers = 0u;
    uint32_t vec_bytes = 0u;
    uint32_t cur_lo = decl_lo;
    uint32_t cur_hi = limit;

    while (nlayers < 8u && cur_lo < cur_hi)
    {
        WfOptLayer* const ly = &layers[nlayers];
        ly->ptr_count = 0u;
        ly->suffix_start = 0u;
        ly->suffix_end = 0u;
        uint32_t q = cur_lo;
        while (q < cur_hi && (kinds[q] == WF_TOK_STAR || kinds[q] == WF_TOK_KW_CONST ||
                              kinds[q] == WF_TOK_KW_VOLATILE || kinds[q] == WF_TOK_KW_RESTRICT ||
                              kinds[q] == WF_TOK_KW_ATTRIBUTE || wf_opt_is_atomic_tok(eng, kinds[q], datas[q])))
        {
            if (kinds[q] == WF_TOK_KW_ATTRIBUTE)
            {
                wf_opt_parse_attrs(eng, &q, cur_hi, &out->attr, &vec_bytes);
            }
            else if (kinds[q] == WF_TOK_STAR)
            {
                uint8_t pq = 0u;
                q += 1u;
                while (q < cur_hi && (kinds[q] == WF_TOK_KW_CONST || kinds[q] == WF_TOK_KW_VOLATILE ||
                                      kinds[q] == WF_TOK_KW_RESTRICT || wf_opt_is_atomic_tok(eng, kinds[q], datas[q])))
                {
                    if (kinds[q] == WF_TOK_KW_CONST)
                    {
                        pq |= BUSTER_WF_OPT_Q_CONST;
                    }
                    else if (kinds[q] == WF_TOK_KW_RESTRICT)
                    {
                        pq |= BUSTER_WF_OPT_Q_RESTRICT;
                    }
                    else if (wf_opt_is_atomic_tok(eng, kinds[q], datas[q]))
                    {
                        pq |= BUSTER_WF_OPT_Q_ATOMIC;
                    }
                    else
                    {
                        pq |= BUSTER_WF_OPT_Q_VOLATILE;
                    }
                    q += 1u;
                }
                if (ly->ptr_count < sizeof(ly->ptr_quals))
                {
                    ly->ptr_quals[ly->ptr_count++] = pq;
                }
            }
            else
            {
                q += 1u;
            }
        }
        if (q < cur_hi && kinds[q] == WF_TOK_LPAREN && q + 1u < cur_hi &&
            (kinds[q + 1u] == WF_TOK_STAR || kinds[q + 1u] == WF_TOK_LPAREN || kinds[q + 1u] == WF_TOK_IDENT))
        {
            const uint32_t rp = wf_opt_find_matching_rparen(kinds, q + 1u, cur_hi);
            ly->suffix_start = rp < cur_hi ? rp + 1u : cur_hi;
            ly->suffix_end = cur_hi;
            nlayers += 1u;
            cur_lo = q + 1u;
            cur_hi = rp;
        }
        else
        {
            if (q < cur_hi && kinds[q] == WF_TOK_IDENT)
            {
                out->name_id = datas[q++];
            }
            ly->suffix_start = q;
            ly->suffix_end = cur_hi;
            nlayers += 1u;
            break;
        }
    }

    WfOptTypeId ty = sp->base_ty;
    for (uint32_t li = 0u; li < nlayers; li += 1u)
    {
        const WfOptLayer* const ly = &layers[li];
        for (uint32_t pi = 0u; pi < ly->ptr_count; pi += 1u)
        {
            ty = wf_opt_make_ptr(opt, ty, ly->ptr_quals[pi], 0u, 0u);
        }
        uint32_t sq = ly->suffix_start;
        const uint32_t se = ly->suffix_end;
        if (sq < se && kinds[sq] == WF_TOK_LBRACKET)
        {
            uint32_t dims[BUSTER_WF_MAX_DIMS];
            uint32_t nd = 0u;
            while (sq < se && kinds[sq] == WF_TOK_LBRACKET)
            {
                uint32_t d = 0u;
                bool st = false;
                uint8_t bq = 0u;
                wf_opt_parse_bracket(eng, &sq, se, &d, &st, &bq);
                if (nd < BUSTER_WF_MAX_DIMS) // as in wf_opt_param_declarator
                {
                    dims[nd++] = d;
                }
            }
            for (int di = (int)nd - 1; di >= 0; di -= 1)
            {
                ty = wf_opt_make_array(opt, ty, dims[di]);
            }
        }
        else if (sq < se && kinds[sq] == WF_TOK_LPAREN)
        {
            const uint32_t rp = wf_opt_find_matching_rparen(kinds, sq + 1u, se);
            const WfOptTypeId rty = ty;
            if (li + 1u == nlayers)
            {
                wf_opt_parse_param_list_flat(eng, sq + 1u, rp, &out->params);
                ty = wf_opt_make_func(opt, rty, out->params.tys, out->params.nparams, out->params.is_variadic, out->params.is_kr);
                out->is_func = true;
                out->ret_ty = rty;
            }
            else
            {
                WfOptParamList pl;
                wf_opt_parse_param_list_flat(eng, sq + 1u, rp, &pl);
                ty = wf_opt_make_func(opt, rty, pl.tys, pl.nparams, pl.is_variadic, pl.is_kr);
            }
            sq = rp < se ? rp + 1u : se;
        }
        while (sq < se)
        {
            if (kinds[sq] == WF_TOK_KW_ATTRIBUTE || kinds[sq] == WF_TOK_KW_ALIGNAS || kinds[sq] == WF_TOK_KW_NORETURN)
            {
                wf_opt_parse_attrs(eng, &sq, se, &out->attr, &vec_bytes);
            }
            else if (kinds[sq] == WF_TOK_KW_ASM)
            {
                sq += 1u;
                if (sq < se && kinds[sq] == WF_TOK_LPAREN)
                {
                    const uint32_t rp = wf_opt_find_matching_rparen(kinds, sq + 1u, se);
                    sq = rp < se ? rp + 1u : se;
                }
            }
            else
            {
                break;
            }
        }
    }
    if (vec_bytes != 0u && ty != 0u && ty < opt->type_count)
    {
        // `int v __attribute__((vector_size(16)))`: the engine refuses a declarator whose lanes these can't be.
        ty = wf_opt_make_vector_cold(opt, ty, opt->types[ty].quals, opt->types[ty].flags, vec_bytes, 0u);
    }
    if ((out->attr.flags & (BUSTER_WF_OPT_ATTR_MAY_ALIAS | BUSTER_WF_OPT_ATTR_PACKED | BUSTER_WF_OPT_ATTR_ALIGNED)) != 0u)
    {
        const uint8_t tf = ((out->attr.flags & BUSTER_WF_OPT_ATTR_MAY_ALIAS) != 0u ? BUSTER_WF_OPT_TF_MAY_ALIAS : 0u) |
                           ((out->attr.flags & BUSTER_WF_OPT_ATTR_PACKED) != 0u ? BUSTER_WF_OPT_TF_PACKED : 0u);
        ty = wf_opt_add_quals(opt, ty, 0u, tf, out->attr.align);
    }
    out->full_ty = ty;
    out->ok = (ty != 0u);
}

// Iterative C17 declarator parser given already-parsed specifiers `sp` and declarator slice [decl_lo..limit).
static void wf_opt_parse_declarator_with_spec(
    WfEngine* eng, const WfOptSpecRes* sp, uint32_t decl_lo, uint32_t limit, WfOptDeclParsed* out)
{
    WfOptCtx* const opt = eng->opt;
    const uint8_t* const kinds = eng->tile->kind;
    const uint32_t* const datas = eng->tile->data;
    out->name_id = 0u;
    out->full_ty = 0u;
    out->ret_ty = 0u;
    out->attr = (WfOptDeclAttr){ 0 };
    out->params.nparams = 0u;
    out->params.is_variadic = false;
    out->params.is_kr = false;
    out->params.has_typeof = false;
    out->is_func = false;
    out->is_typedef = false;
    out->has_typeof = sp->has_typeof;
    out->ok = false;

    if (BUSTER_LIKELY(sp->seen && sp->base_ty != 0u))
    {
        out->attr = sp->attr;
        out->is_typedef = sp->is_typedef;

        // Fast path for plain `[* [quals] ...] ident [(params)]` declarators (~90% of struct fields, globals & fn decls).
        uint32_t fq = decl_lo;
        WfOptTypeId fty = sp->base_ty;
        while (fq < limit && kinds[fq] == WF_TOK_STAR)
        {
            fq += 1u;
            uint8_t pq = 0u;
            while (fq < limit && (kinds[fq] == WF_TOK_KW_CONST || kinds[fq] == WF_TOK_KW_VOLATILE ||
                                  kinds[fq] == WF_TOK_KW_RESTRICT))
            {
                pq |= kinds[fq] == WF_TOK_KW_CONST
                          ? BUSTER_WF_OPT_Q_CONST
                          : (kinds[fq] == WF_TOK_KW_RESTRICT ? BUSTER_WF_OPT_Q_RESTRICT
                                                             : BUSTER_WF_OPT_Q_VOLATILE);
                fq += 1u;
            }
            if (fq < limit && (kinds[fq] == WF_TOK_KW_ATTRIBUTE || wf_opt_is_atomic_tok(eng, kinds[fq], datas[fq])))
            {
                fty = 0u;
                break;
            }
            fty = wf_opt_make_ptr(opt, fty, pq, 0u, 0u);
        }
        if (fty != 0u && fq < limit && kinds[fq] == WF_TOK_IDENT &&
            (out->attr.flags & (BUSTER_WF_OPT_ATTR_MAY_ALIAS | BUSTER_WF_OPT_ATTR_PACKED | BUSTER_WF_OPT_ATTR_ALIGNED)) == 0u)
        {
            if (fq + 1u == limit)
            {
                out->name_id = datas[fq];
                out->full_ty = fty;
                out->ok = true;
            }
            else if (fq + 2u < limit && kinds[fq + 1u] == WF_TOK_LPAREN && kinds[limit - 1u] == WF_TOK_RPAREN)
            {
                const uint32_t rp = wf_opt_find_matching_rparen(kinds, fq + 2u, limit);
                if (rp + 1u == limit)
                {
                    out->name_id = datas[fq];
                    wf_opt_parse_param_list_flat(eng, fq + 2u, rp, &out->params);
                    out->full_ty = wf_opt_make_func(opt, fty, out->params.tys, out->params.nparams,
                                                    out->params.is_variadic, out->params.is_kr);
                    out->is_func = true;
                    out->ret_ty = fty;
                    out->ok = true;
                }
            }
        }
        if (BUSTER_UNLIKELY(!out->ok))
        {
            wf_opt_parse_declarator_slow_cold(eng, sp, decl_lo, limit, out);
        }
    }
    else
    {
        out->attr = (WfOptDeclAttr){ 0 };
        out->is_typedef = false;
    }
}

static void wf_opt_parse_declarator(WfEngine* eng, uint32_t start, uint32_t limit, WfOptDeclParsed* out)
{
    const uint8_t* const kinds = eng->tile->kind;
    uint32_t p = start;
    while (p < limit && (kinds[p] == WF_TOK_SEMI || kinds[p] == WF_TOK_KW_EXTENSION))
    {
        p += 1u;
    }
    const WfOptSpecRes sp = wf_opt_parse_decl_spec(eng, &p, limit);
    wf_opt_parse_declarator_with_spec(eng, &sp, p, limit, out);
}

// ---------------------------------------------------------------------------
// 7. File-Scope Declaration, Struct Field & Function Capture Hooks (Opt-1.2/1.3)
// ---------------------------------------------------------------------------

static void wf_opt_record_typedef_struct_cold(WfEngine* eng, uint32_t tag_id, uint32_t typedef_id, uint32_t sid, bool is_union)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->capture_active && sid < opt->struct_meta_cap)
    {
        wf_opt_ensure_ident_meta(eng, typedef_id);
        wf_opt_touch_struct(opt, sid);
        opt->struct_meta[sid].tag_id = tag_id;
        opt->struct_meta[sid].is_union = is_union ? 1u : 0u;
        const WfOptType st = {
            .kind = is_union ? WF_OPT_TY_UNION : WF_OPT_TY_STRUCT,
            .quals = 0u,
            .flags = opt->struct_meta[sid].is_packed != 0u ? BUSTER_WF_OPT_TF_PACKED : 0u,
            .meta_flags = 0u,
            .target = sid,
            .aux = tag_id,
            .tbaa_class = 0u,
            .align = opt->struct_meta[sid].align,
        };
        const WfOptTypeId sty = wf_opt_intern_type(opt, st);
        opt->struct_meta[sid].opt_ty = sty;
        opt->struct_meta[sid].tbaa_class = opt->types[sty].tbaa_class;
        wf_opt_set_ident_meta(eng, typedef_id, sty, 0u, 0u);
    }
}

// Capture full WfOptFieldMeta for every field of struct/union `sid` when wf_parse_struct_body_cold finishes.
static void wf_opt_record_struct_fields_cold(
    WfEngine* eng, uint32_t sid, bool is_union, bool is_packed, uint32_t attr_align,
    uint32_t body_start, uint32_t body_end)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->capture_active && sid != 0u && sid < opt->struct_meta_cap)
    {
        const uint8_t* const kinds = eng->tile->kind;
        if (BUSTER_UNLIKELY(opt->pending_decl_active != 0u))
        {
            wf_opt_materialize_deps_in_range(eng, kinds, eng->tile->data, body_start, body_end, false);
        }
        wf_opt_touch_struct(opt, sid);
        opt->struct_meta[sid].is_union = is_union ? 1u : 0u;
        if (is_packed)
        {
            opt->struct_meta[sid].is_packed = 1u;
            opt->struct_meta[sid].attr_flags |= BUSTER_WF_OPT_ATTR_PACKED;
        }
        if (attr_align > opt->struct_meta[sid].align)
        {
            opt->struct_meta[sid].align = (uint16_t)attr_align;
            opt->struct_meta[sid].attr_flags |= BUSTER_WF_OPT_ATTR_ALIGNED;
        }
        const WfOptType st = {
            .kind = is_union ? WF_OPT_TY_UNION : WF_OPT_TY_STRUCT,
            .quals = 0u,
            .flags = (opt->struct_meta[sid].is_packed != 0u ? BUSTER_WF_OPT_TF_PACKED : 0u) |
                     ((opt->struct_meta[sid].attr_flags & BUSTER_WF_OPT_ATTR_MAY_ALIAS) != 0u ? BUSTER_WF_OPT_TF_MAY_ALIAS : 0u),
            .meta_flags = 0u,
            .target = sid,
            .aux = opt->struct_meta[sid].tag_id,
            .tbaa_class = 0u,
            .align = opt->struct_meta[sid].align,
        };
        const WfOptTypeId sty = wf_opt_intern_type(opt, st);
        opt->struct_meta[sid].opt_ty = sty;
        opt->struct_meta[sid].tbaa_class = opt->types[sty].tbaa_class;

        // Parse each `;`-terminated member declaration in [body_start .. body_end) and match to eng->fields[].
        uint32_t p = body_start;
        while (p < body_end && kinds[p] != WF_TOK_RBRACE)
        {
            if (kinds[p] == WF_TOK_SEMI || kinds[p] == WF_TOK_KW_EXTENSION)
            {
                p += 1u;
                continue;
            }
            if (kinds[p] == WF_TOK_KW_STATIC_ASSERT)
            {
                while (p < body_end && kinds[p] != WF_TOK_SEMI)
                {
                    p += 1u;
                }
                if (p < body_end)
                {
                    p += 1u;
                }
                continue;
            }
            // Locate top-level `;` ending this member declaration.
            uint32_t semi = p;
            uint32_t bd = 0u;
            uint32_t pd = 0u;
            while (semi < body_end)
            {
                const uint8_t k = kinds[semi];
                if (k == WF_TOK_LBRACE)
                {
                    bd += 1u;
                }
                else if (k == WF_TOK_RBRACE)
                {
                    if (bd == 0u)
                    {
                        break;
                    }
                    bd -= 1u;
                }
                else if (k == WF_TOK_LPAREN)
                {
                    pd += 1u;
                }
                else if (k == WF_TOK_RPAREN && pd > 0u)
                {
                    pd -= 1u;
                }
                else if (k == WF_TOK_SEMI && bd == 0u && pd == 0u)
                {
                    break;
                }
                semi += 1u;
            }
            // Parse base specifiers once, then each comma-separated declarator (`int a, *b;`).
            uint32_t sp_end = p;
            const WfOptSpecRes sp = wf_opt_parse_decl_spec(eng, &sp_end, semi);
            if (sp.seen && sp_end < semi)
            {
                uint32_t dcur = sp_end;
                while (dcur < semi)
                {
                    uint32_t dlim = dcur;
                    uint32_t dpd = 0u;
                    uint32_t dbd = 0u;
                    while (dlim < semi)
                    {
                        const uint8_t dk = kinds[dlim];
                        if (dk == WF_TOK_LPAREN)
                        {
                            dpd += 1u;
                        }
                        else if (dk == WF_TOK_RPAREN && dpd > 0u)
                        {
                            dpd -= 1u;
                        }
                        else if (dk == WF_TOK_LBRACKET)
                        {
                            dbd += 1u;
                        }
                        else if (dk == WF_TOK_RBRACKET && dbd > 0u)
                        {
                            dbd -= 1u;
                        }
                        else if (dk == WF_TOK_COMMA && dpd == 0u && dbd == 0u)
                        {
                            break;
                        }
                        dlim += 1u;
                    }
                    // Trim bitfield `: width` before parsing the declarator.
                    uint32_t colon = dcur;
                    uint32_t cpd = 0u;
                    while (colon < dlim)
                    {
                        if (kinds[colon] == WF_TOK_LPAREN)
                        {
                            cpd += 1u;
                        }
                        else if (kinds[colon] == WF_TOK_RPAREN && cpd > 0u)
                        {
                            cpd -= 1u;
                        }
                        else if (kinds[colon] == WF_TOK_COLON && cpd == 0u)
                        {
                            break;
                        }
                        colon += 1u;
                    }
                    WfOptDeclParsed dp;
                    wf_opt_parse_declarator_with_spec(eng, &sp, dcur, colon, &dp);
                    if (dp.ok && dp.name_id != 0u)
                    {
                        for (uint32_t fi = eng->structs[sid].first_field; fi != 0u; fi = eng->struct_fields[fi].next_field)
                        {
                            if (eng->struct_fields[fi].field_id == dp.name_id && fi < opt->field_meta_cap)
                            {
                                wf_opt_touch_field(opt, fi);
                                opt->field_meta[fi] = (WfOptFieldMeta){
                                    .opt_ty = dp.full_ty,
                                    .attr_flags = dp.attr.flags,
                                    .align = dp.attr.align,
                                    .pad0 = 0u,
                                };
                                break;
                            }
                        }
                    }
                    dcur = dlim < semi ? dlim + 1u : semi;
                }
            }
            p = semi < body_end && kinds[semi] == WF_TOK_SEMI ? semi + 1u : semi;
        }
        opt->struct_meta[sid].fields_captured = 1u;
    }
}

// Where the declarator at FROM ends with its initializer: at the first `,` or `;` outside of all brackets, or at END. HDR_END gets the end of
// the declarator alone, at its `=`. It looks only at brackets, separators and `=`, and at none inside of plain parentheses. A closing bracket
// that nothing opened doesn't count.
static uint32_t wf_opt_decl_item_end(const WfTile* tile, uint32_t from, uint32_t end, uint32_t* hdr_end)
{
    _Static_assert(WF_TOK_LPAREN == 16 && WF_TOK_COMMA == 23, "the brackets, `;` and `,` are eight kinds in a row");
    const __m512i eights = _mm512_set1_epi8((char)0xf8);
    const __m512i first = _mm512_set1_epi8((char)WF_TOK_LPAREN);
    const __m512i closing = _mm512_set1_epi8((char)WF_TOK_RPAREN);
    const __m512i assign = _mm512_set1_epi8((char)WF_TOK_ASSIGN);
    const uint8_t* const kinds = tile->kind;
    uint32_t parens = 0u;
    uint32_t brackets = 0u;
    uint32_t braces = 0u;
    uint32_t header = end;
    uint32_t item_end = end;
    uint32_t at = from;
    bool initialized = false;
    while (at < end)
    {
        const __mmask64 live = _bzhi_u64(UINT64_MAX, end - at < 64u ? end - at : 64u);
        const __m512i k = _mm512_loadu_si512((const void*)(kinds + at));
        const uint64_t open = _mm512_mask_cmpeq_epi8_mask(live, k, first);
        const uint64_t close = _mm512_mask_cmpeq_epi8_mask(live, k, closing);
        const uint64_t row = _mm512_mask_cmpeq_epi8_mask(live, _mm512_and_si512(k, eights), first);
        const uint64_t others = row & ~(open | close);
        uint64_t rest = row | _mm512_mask_cmpeq_epi8_mask(live, k, assign);
        uint32_t next = at + 64u;
        while (rest != 0u)
        {
            const uint32_t p = at + (uint32_t)_tzcnt_u64(rest);
            const uint8_t kind = kinds[p];
            const bool outside = (parens | brackets | braces) == 0u;
            rest = _blsr_u64(rest);
            if (kind == WF_TOK_LPAREN)
            {
                // Over the whole pair, unless it goes on behind this block or has other brackets in it.
                const uint64_t pair = outside ? wf_opt_up_to_closing(rest & open, rest & close, 0u) : 0u;
                const uint64_t skipped = (rest & others & pair) == 0u ? pair : 0u;
                parens += skipped == 0u ? 1u : 0u;
                rest &= ~skipped;
            }
            else if (kind == WF_TOK_RPAREN)
            {
                parens -= parens != 0u ? 1u : 0u;
            }
            else if (kind == WF_TOK_LBRACKET)
            {
                brackets += 1u;
            }
            else if (kind == WF_TOK_RBRACKET)
            {
                brackets -= brackets != 0u ? 1u : 0u;
            }
            else if (kind == WF_TOK_LBRACE && outside && initialized)
            {
                // Over the whole `{ ... }` of an initializer.
                next = wf_next_close_top(tile, p, end) + 1u;
                rest = 0u;
            }
            else if (kind == WF_TOK_LBRACE)
            {
                braces += 1u;
            }
            else if (kind == WF_TOK_RBRACE)
            {
                braces -= braces != 0u ? 1u : 0u;
            }
            else if (outside && kind == WF_TOK_ASSIGN)
            {
                header = initialized ? header : p;
                initialized = true;
            }
            else if (outside)
            {
                header = initialized ? header : p;
                item_end = p;
                next = end;
                rest = 0u;
            }
        }
        at = next;
    }
    *hdr_end = header;
    return item_end;
}

// Parse and record file-scope declaration(s) (typedef, global variables, or function prototypes) in [decl_start..decl_end)
// from the current eng->tile->kind/data. All typedef/redecl dependencies must already be materialized.
static void wf_opt_parse_file_decl_tokens_cold(WfEngine* eng, uint32_t decl_start, uint32_t decl_end)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->capture_active && decl_start < decl_end)
    {
        const uint8_t* const kinds = eng->tile->kind;
        const uint32_t* const datas = eng->tile->data;
        uint32_t p = decl_start;
        while (p < decl_end && (kinds[p] == WF_TOK_SEMI || kinds[p] == WF_TOK_KW_EXTENSION))
        {
            p += 1u;
        }
        const WfOptSpecRes sp = wf_opt_parse_decl_spec(eng, &p, decl_end);
        if (sp.seen && sp.base_ty != 0u)
        {
            bool fast_done = false;
            if ((sp.attr.flags & (BUSTER_WF_OPT_ATTR_MAY_ALIAS | BUSTER_WF_OPT_ATTR_PACKED | BUSTER_WF_OPT_ATTR_ALIGNED)) == 0u)
            {
                const uint32_t end = (decl_end > p && kinds[decl_end - 1u] == WF_TOK_SEMI) ? (decl_end - 1u) : decl_end;
                uint32_t fq = p;
                WfOptTypeId fty = sp.base_ty;
                while (fq < end && kinds[fq] == WF_TOK_STAR)
                {
                    fq += 1u;
                    uint8_t pq = 0u;
                    while (fq < end && (kinds[fq] == WF_TOK_KW_CONST || kinds[fq] == WF_TOK_KW_VOLATILE ||
                                        kinds[fq] == WF_TOK_KW_RESTRICT))
                    {
                        pq |= kinds[fq] == WF_TOK_KW_CONST
                                  ? BUSTER_WF_OPT_Q_CONST
                                  : (kinds[fq] == WF_TOK_KW_RESTRICT ? BUSTER_WF_OPT_Q_RESTRICT
                                                                     : BUSTER_WF_OPT_Q_VOLATILE);
                        fq += 1u;
                    }
                    if (fq < end && (kinds[fq] == WF_TOK_KW_ATTRIBUTE || wf_opt_is_atomic_tok(eng, kinds[fq], datas[fq])))
                    {
                        fty = 0u;
                        break;
                    }
                    fty = wf_opt_make_ptr(opt, fty, pq, 0u, 0u);
                }
                if (fty != 0u && fq < end && kinds[fq] == WF_TOK_IDENT)
                {
                    const uint32_t name_id = datas[fq];
                    if (fq + 1u == end ||
                        (fq + 3u == end && kinds[fq + 1u] == WF_TOK_ASSIGN && kinds[fq + 2u] != WF_TOK_COMMA) ||
                        (fq + 3u < end && kinds[fq + 1u] == WF_TOK_ASSIGN && kinds[fq + 2u] == WF_TOK_LBRACE &&
                         wf_next_close_top(eng->tile, fq + 2u, end) + 1u == end))
                    {
                        if (name_id != 0u)
                        {
                            if (BUSTER_UNLIKELY(sp.has_typeof || (name_id <= eng->ident_count && wf_ident_code(eng, name_id) != 0u)))
                            {
                                fty = wf_opt_refine_ident_volatile_cold(eng, name_id, fty, sp.has_typeof);
                            }
                            const uint32_t aidx = wf_opt_record_attr(opt, &sp.attr);
                            wf_opt_set_ident_meta(eng, name_id, fty, sp.attr.flags, aidx);
                        }
                        fast_done = true;
                    }
                    else if (fq + 2u < end && kinds[fq + 1u] == WF_TOK_LPAREN && kinds[end - 1u] == WF_TOK_RPAREN)
                    {
                        const uint32_t rp = wf_opt_find_matching_rparen(kinds, fq + 2u, end);
                        if (rp + 1u == end)
                        {
                            if (name_id != 0u)
                            {
                                WfOptParamList pl;
                                wf_opt_parse_param_list_flat(eng, fq + 2u, rp, &pl);
                                WfOptTypeId full_ty =
                                    wf_opt_make_func(opt, fty, pl.tys, pl.nparams, pl.is_variadic, pl.is_kr);
                                if (BUSTER_UNLIKELY(sp.has_typeof || (name_id <= eng->ident_count && wf_ident_code(eng, name_id) != 0u)))
                                {
                                    full_ty = wf_opt_refine_ident_volatile_cold(eng, name_id, full_ty, sp.has_typeof);
                                }
                                const uint32_t aidx = wf_opt_record_attr(opt, &sp.attr);
                                wf_opt_set_ident_meta(eng, name_id, full_ty, sp.attr.flags, aidx);
                            }
                            fast_done = true;
                        }
                    }
                }
            }
            if (!fast_done)
            {
                uint32_t cur = p;
                while (cur < decl_end)
                {
                    uint32_t hdr_end = 0u;
                    const uint32_t item_end = wf_opt_decl_item_end(eng->tile, cur, decl_end, &hdr_end);
                    WfOptDeclParsed dp;
                    wf_opt_parse_declarator_with_spec(eng, &sp, cur, hdr_end, &dp);
                    if (dp.ok && dp.name_id != 0u)
                    {
                        if (BUSTER_UNLIKELY(sp.has_typeof || (dp.name_id <= eng->ident_count && wf_ident_code(eng, dp.name_id) != 0u)))
                        {
                            dp.full_ty = wf_opt_refine_ident_volatile_cold(eng, dp.name_id, dp.full_ty, sp.has_typeof);
                        }
                        const uint32_t aidx = wf_opt_record_attr(opt, &dp.attr);
                        wf_opt_set_ident_meta(eng, dp.name_id, dp.full_ty, dp.attr.flags, aidx);
                    }
                    if (item_end >= decl_end || kinds[item_end] != WF_TOK_COMMA)
                    {
                        break;
                    }
                    cur = item_end + 1u;
                }
            }
        }
    }
}

static inline bool wf_opt_pending_decl_has_typeof(const WfEngine* eng, const WfOptCtx* opt, uint32_t decl_idx)
{
    bool has = false;
    if (decl_idx != 0u)
    {
        const WfOptPendingDecl pd = opt->pending_decls[decl_idx];
        const bool in_tile = (pd.tok_off & BUSTER_WF_OPT_DECL_IN_TILE) != 0u;
        const uint32_t off = pd.tok_off & ~BUSTER_WF_OPT_DECL_IN_TILE;
        const uint8_t* const dk = (in_tile ? eng->main_tile->kind_buf0 : opt->store.tok_kind) + off;
        for (uint32_t i = 0u; i < pd.tok_len; i += 1u)
        {
            if (dk[i] == WF_TOK_KW_TYPEOF)
            {
                has = true;
                break;
            }
        }
    }
    return has;
}

// Conservative fallback if a cyclic dependency exceeds the DFS stack depth: replay all remaining pending decls in source order.
BUSTER_WF_COLD
static void wf_opt_materialize_all_pending_cold(WfEngine* eng)
{
    WfOptCtx* const opt = eng->opt;
    for (uint32_t idx = 1u; idx < opt->pending_decl_count; idx += 1u)
    {
        const WfOptPendingDecl pd = opt->pending_decls[idx];
        if (pd.ident_id != 0u && pd.ident_id < opt->ident_meta_cap && opt->pending_decl_head[pd.ident_id] != 0u)
        {
            const bool in_tile = (pd.tok_off & BUSTER_WF_OPT_DECL_IN_TILE) != 0u;
            const uint32_t off = pd.tok_off & ~BUSTER_WF_OPT_DECL_IN_TILE;
            eng->tile->kind = in_tile ? eng->main_tile->kind_buf0 : opt->store.tok_kind;
            eng->tile->data = in_tile ? eng->main_tile->base_data : opt->store.tok_data;
            wf_opt_parse_file_decl_tokens_cold(eng, off, off + pd.tok_len);
        }
    }
    for (uint32_t idx = 1u; idx < opt->pending_decl_count; idx += 1u)
    {
        const uint32_t pid = opt->pending_decls[idx].ident_id;
        if (pid != 0u && pid < opt->ident_meta_cap)
        {
            opt->pending_decl_head[pid] = 0u;
        }
    }
    opt->pending_decl_count = 1u;
    opt->pending_decl_active = 0u;
}

// Replays all pending declarations in chronological file order with scopes suspended and tile pointers restored.
BUSTER_WF_COLD
static void wf_opt_flush_pending_decls_cold(WfEngine* eng)
{
    WfOptCtx* const opt = eng->opt;
    const bool pending = opt != NULL && opt->pending_decl_active != 0u;
    const WfHiddenScopes hidden = pending ? wf_hide_scopes(eng) : (WfHiddenScopes){ 0 };
    if (pending && !hidden.rows.no_room)
    {
        const uint32_t saved_name_fn = wf_opt_names_for(eng, BUSTER_WF_OPT_NAMES_END);
        uint8_t* const saved_kind = eng->tile->kind;
        uint32_t* const saved_data = eng->tile->data;
        const bool saved_mat = opt->materializing_decl;
        opt->materializing_decl = true;
        wf_opt_materialize_all_pending_cold(eng);
        opt->materializing_decl = saved_mat;
        eng->tile->kind = saved_kind;
        eng->tile->data = saved_data;
        (void)wf_opt_names_for(eng, saved_name_fn);
        wf_show_scopes(eng, hidden);
    }
}

typedef struct WfOptMatFrame WfOptMatFrame;
struct WfOptMatFrame
{
    uint32_t id;
    uint32_t decl;
    uint32_t pos;
    bool has_typeof;
};

// Materialize ID and all transitive pending typedef / typeof dependencies iteratively (zero recursion).
// Every stack entry is an active ancestor (gray), so sibling dependencies always complete before their dependents,
// and chains deeper than the 256-entry stack peel bottom-up across rounds without dropping dependencies.
BUSTER_WF_COLD
static void wf_opt_materialize_ident_cold(WfEngine* eng, uint32_t id)
{
    WfOptCtx* const opt = eng->opt;
    const bool pending = opt != NULL && id < opt->ident_meta_cap && opt->pending_decl_head[id] != 0u;
    const WfHiddenScopes hidden = pending ? wf_hide_scopes(eng) : (WfHiddenScopes){ 0 };
    if (pending && !hidden.rows.no_room)
    {
        const uint32_t saved_name_fn = wf_opt_names_for(eng, BUSTER_WF_OPT_NAMES_END);
        uint8_t* const saved_kind = eng->tile->kind;
        uint32_t* const saved_data = eng->tile->data;
        const bool saved_mat = opt->materializing_decl;
        opt->materializing_decl = true;

        uint32_t root = id;
        uint32_t stall_rounds = 0u;
        while (opt->pending_decl_head[id] != 0u)
        {
            WfOptMatFrame stack[256];
            uint32_t sp = 1u;
            const uint32_t root_decl = opt->pending_decl_head[root];
            stack[0] = (WfOptMatFrame){
                .id = root,
                .decl = root_decl,
                .pos = 0u,
                .has_typeof = wf_opt_pending_decl_has_typeof(eng, opt, root_decl),
            };
            bool parsed_any = false;
            bool need_all = false;
            uint32_t overflow_dep = 0u;
            while (sp > 0u)
            {
                WfOptMatFrame* const fr = &stack[sp - 1u];
                const uint32_t cur_id = fr->id;
                if (opt->pending_decl_head[cur_id] == 0u)
                {
                    sp -= 1u;
                    continue;
                }
                uint32_t next_dep = 0u;
                while (fr->decl != 0u && next_dep == 0u && !need_all)
                {
                    const WfOptPendingDecl pd = opt->pending_decls[fr->decl];
                    const bool in_tile = (pd.tok_off & BUSTER_WF_OPT_DECL_IN_TILE) != 0u;
                    const uint32_t off = pd.tok_off & ~BUSTER_WF_OPT_DECL_IN_TILE;
                    const uint8_t* const dk = (in_tile ? eng->main_tile->kind_buf0 : opt->store.tok_kind) + off;
                    const uint32_t* const dd = (in_tile ? eng->main_tile->base_data : opt->store.tok_data) + off;
                    while (fr->pos < pd.tok_len)
                    {
                        const uint32_t i = fr->pos++;
                        if (dk[i] == WF_TOK_IDENT)
                        {
                            const uint32_t dep = dd[i];
                            if (dep != cur_id && dep < opt->ident_meta_cap && opt->pending_decl_head[dep] != 0u &&
                                (fr->has_typeof || wf_bind_sym_kind(eng->binds[dep]) == WF_SYM_TYPEDEF))
                            {
                                bool active = false;
                                for (uint32_t s_i = 0u; s_i < sp; s_i += 1u)
                                {
                                    if (stack[s_i].id == dep)
                                    {
                                        active = true;
                                        break;
                                    }
                                }
                                if (active || opt->pending_decl_head[dep] > fr->decl)
                                {
                                    // Dependency is active on the stack or refined by a later pending declaration:
                                    // replay all remaining pending declarations in chronological file order (#6546).
                                    need_all = true;
                                    break;
                                }
                                next_dep = dep;
                                break;
                            }
                        }
                    }
                    if (next_dep == 0u && !need_all)
                    {
                        fr->decl = pd.prev;
                        fr->pos = 0u;
                        fr->has_typeof = wf_opt_pending_decl_has_typeof(eng, opt, fr->decl);
                    }
                }
                if (need_all)
                {
                    break;
                }
                if (next_dep != 0u)
                {
                    if (sp < 256u)
                    {
                        const uint32_t dep_decl = opt->pending_decl_head[next_dep];
                        stack[sp] = (WfOptMatFrame){
                            .id = next_dep,
                            .decl = dep_decl,
                            .pos = 0u,
                            .has_typeof = wf_opt_pending_decl_has_typeof(eng, opt, dep_decl),
                        };
                        sp += 1u;
                    }
                    else
                    {
                        overflow_dep = next_dep;
                        break;
                    }
                }
                else
                {
                    sp -= 1u;
                    // Reverse chain in place so declarations replay oldest-to-newest.
                    uint32_t rev = 0u;
                    uint32_t node = opt->pending_decl_head[cur_id];
                    opt->pending_decl_head[cur_id] = 0u;
                    while (node != 0u)
                    {
                        const uint32_t next = opt->pending_decls[node].prev;
                        opt->pending_decls[node].prev = rev;
                        rev = node;
                        node = next;
                    }
                    while (rev != 0u)
                    {
                        const WfOptPendingDecl pd = opt->pending_decls[rev];
                        const bool in_tile = (pd.tok_off & BUSTER_WF_OPT_DECL_IN_TILE) != 0u;
                        const uint32_t off = pd.tok_off & ~BUSTER_WF_OPT_DECL_IN_TILE;
                        eng->tile->kind = in_tile ? eng->main_tile->kind_buf0 : opt->store.tok_kind;
                        eng->tile->data = in_tile ? eng->main_tile->base_data : opt->store.tok_data;
                        if (opt->pending_decl_active > 0u)
                        {
                            opt->pending_decl_active -= 1u;
                        }
                        wf_opt_parse_file_decl_tokens_cold(eng, off, off + pd.tok_len);
                        rev = pd.prev;
                    }
                    parsed_any = true;
                }
            }
            if (need_all)
            {
                wf_opt_materialize_all_pending_cold(eng);
                break;
            }
            if (overflow_dep != 0u)
            {
                stall_rounds = parsed_any ? 0u : stall_rounds + 1u;
                if (stall_rounds > 1024u)
                {
                    wf_opt_materialize_all_pending_cold(eng);
                    break;
                }
                root = overflow_dep;
            }
            else
            {
                stall_rounds = 0u;
                root = id;
            }
        }

        opt->materializing_decl = saved_mat;
        eng->tile->kind = saved_kind;
        eng->tile->data = saved_data;
        (void)wf_opt_names_for(eng, saved_name_fn);
        wf_show_scopes(eng, hidden);
    }
}

// Materialize pending file-scope declarations referenced by [lo..hi) before eager parsing.
static void wf_opt_materialize_deps_in_range(
    WfEngine* eng, const uint8_t* kinds, const uint32_t* datas, uint32_t lo, uint32_t hi, bool all_idents)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->pending_decl_active != 0u && lo < hi)
    {
        bool scan_all = all_idents;
        if (!scan_all)
        {
            for (uint32_t i = lo; i < hi; i += 1u)
            {
                if (kinds[i] == WF_TOK_KW_TYPEOF)
                {
                    scan_all = true;
                    break;
                }
            }
        }
        for (uint32_t i = lo; i < hi; i += 1u)
        {
            if (kinds[i] == WF_TOK_IDENT)
            {
                const uint32_t dep = datas[i];
                if (dep < opt->ident_meta_cap && opt->pending_decl_head[dep] != 0u &&
                    (scan_all || wf_bind_sym_kind(eng->binds[dep]) == WF_SYM_TYPEDEF))
                {
                    wf_opt_materialize_ident_cold(eng, dep);
                }
            }
        }
    }
}

// Whether a single-declarator file-scope declaration in [decl_start..decl_end) has no brace body, no comma (when
// no_comma is set for global vars), and no struct/union tag attribute side effects, so it can be parsed lazily.
static inline bool wf_opt_can_defer_decl(const uint8_t* kinds, uint32_t decl_start, uint32_t decl_end, bool no_comma)
{
    bool ok = decl_start < decl_end;
    const __m512i v_lbrace = _mm512_set1_epi8((char)WF_TOK_LBRACE);
    const __m512i v_typeof = _mm512_set1_epi8((char)WF_TOK_KW_TYPEOF);
    const __m512i v_struct = _mm512_set1_epi8((char)WF_TOK_KW_STRUCT);
    const __m512i v_union = _mm512_set1_epi8((char)WF_TOK_KW_UNION);
    const __m512i v_comma = _mm512_set1_epi8((char)WF_TOK_COMMA);
    for (uint32_t at = decl_start; ok && at < decl_end; at += 64u)
    {
        const __mmask64 live = _bzhi_u64(UINT64_MAX, decl_end - at < 64u ? decl_end - at : 64u);
        const __m512i k = _mm512_loadu_si512((const void*)(kinds + at));
        uint64_t bad = _mm512_mask_cmpeq_epi8_mask(live, k, v_lbrace) |
                       _mm512_mask_cmpeq_epi8_mask(live, k, v_typeof);
        if (no_comma)
        {
            bad |= _mm512_mask_cmpeq_epi8_mask(live, k, v_comma);
        }
        if (BUSTER_UNLIKELY(bad != 0u))
        {
            ok = false;
        }
        else
        {
            uint64_t su = _mm512_mask_cmpeq_epi8_mask(live, k, v_struct) |
                          _mm512_mask_cmpeq_epi8_mask(live, k, v_union);
            while (su != 0u)
            {
                const uint32_t j = at + (uint32_t)_tzcnt_u64(su);
                su = _blsr_u64(su);
                const uint8_t k1 = j + 1u < decl_end ? kinds[j + 1u] : 0u;
                const uint8_t k2 = j + 2u < decl_end ? kinds[j + 2u] : 0u;
                if (k1 == WF_TOK_KW_ATTRIBUTE || k1 == WF_TOK_KW_ALIGNAS || k1 == WF_TOK_KW_EXTENSION ||
                    k2 == WF_TOK_KW_ATTRIBUTE || k2 == WF_TOK_KW_ALIGNAS || k2 == WF_TOK_KW_EXTENSION)
                {
                    ok = false;
                    break;
                }
            }
        }
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_opt_grow_tok_store_cold(WfOptUnitStore* s, uint64_t need_toks);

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
            opt->ident_meta[new_id] = opt->ident_meta[old_id];
            opt->ident_meta[old_id] = (WfOptIdentMeta){ 0 };
        }
    }
    return moved;
}

// Record a file-scope declaration in [decl_start..decl_end): on single-tile units (zero-copy in main_tile), defer
// parsing until first use when a single declarator name is known and no side effects require immediate parsing (#6546).
// Multi-tile units parse immediately so dead header declarations never copy into or fragment opt->store.
static void wf_opt_record_file_decl_cold(WfEngine* eng, uint32_t decl_start, uint32_t decl_end, uint32_t name_id, bool no_comma)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->capture_active && decl_start < decl_end)
    {
        const uint8_t* const kinds = eng->tile->kind;
        const uint32_t* const datas = eng->tile->data;
        const uint32_t tok_len = decl_end - decl_start;
        bool deferred = false;
        const bool redecl_pending_td = opt->pending_decl_active != 0u && name_id != 0u &&
                                       name_id < opt->ident_meta_cap && opt->pending_decl_head[name_id] != 0u &&
                                       wf_bind_sym_kind(eng->binds[name_id]) == WF_SYM_TYPEDEF;
        if (BUSTER_UNLIKELY(redecl_pending_td))
        {
            wf_opt_flush_pending_decls_cold(eng);
        }
        const bool in_tile_decls = !eng->multi_tile && !eng->pipe_active && eng->tile == eng->main_tile && kinds == eng->main_tile->kind_buf0 &&
                                   datas == eng->main_tile->base_data && eng->main_tile->buf1_data != NULL;
        if (in_tile_decls && !opt->cfg.eager_decls && !redecl_pending_td && name_id != 0u &&
            name_id < opt->ident_meta_cap && !wf_opt_name_is_stored(eng, name_id) &&
            opt->pending_decl_count < opt->pending_decl_cap &&
            wf_opt_can_defer_decl(kinds, decl_start, decl_end, no_comma))
        {
            const uint32_t idx = opt->pending_decl_count++;
            opt->pending_decls[idx] = (WfOptPendingDecl){
                .tok_off = decl_start | BUSTER_WF_OPT_DECL_IN_TILE,
                .tok_len = tok_len,
                .prev = opt->pending_decl_head[name_id],
                .ident_id = name_id,
            };
            opt->pending_decl_head[name_id] = idx;
            opt->pending_decl_active += 1u;
            deferred = true;
        }
        if (!deferred)
        {
            if (BUSTER_UNLIKELY(opt->pending_decl_active != 0u))
            {
                wf_opt_materialize_deps_in_range(eng, kinds, datas, decl_start, decl_end, true);
            }
            wf_opt_parse_file_decl_tokens_cold(eng, decl_start, decl_end);
        }
    }
}

// Parses and remembers the specifiers of a file-scope declaration whose initializer spans tiles (#6458).
static void wf_opt_stream_spec_begin_cold(WfEngine* eng, uint32_t decl_start, uint32_t spec_end)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->capture_active)
    {
        const uint8_t* const kinds = eng->tile->kind;
        const uint32_t* const datas = eng->tile->data;
        if (BUSTER_UNLIKELY(opt->pending_decl_active != 0u))
        {
            wf_opt_materialize_deps_in_range(eng, kinds, datas, decl_start, spec_end, true);
        }
        uint32_t p = decl_start;
        while (p < spec_end && (kinds[p] == WF_TOK_SEMI || kinds[p] == WF_TOK_KW_EXTENSION))
        {
            p += 1u;
        }
        opt->stream_spec = wf_opt_parse_decl_spec(eng, &p, spec_end);
    }
}

// Records declarators in [decl_start..decl_end) against the specifiers remembered by wf_opt_stream_spec_begin_cold (#6458).
static void wf_opt_stream_decls_record_cold(WfEngine* eng, uint32_t decl_start, uint32_t decl_end)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->capture_active && opt->stream_spec.seen && opt->stream_spec.base_ty != 0u && decl_start < decl_end)
    {
        const uint8_t* const kinds = eng->tile->kind;
        const uint32_t* const datas = eng->tile->data;
        if (BUSTER_UNLIKELY(opt->pending_decl_active != 0u))
        {
            wf_opt_materialize_deps_in_range(eng, kinds, datas, decl_start, decl_end, true);
        }
        uint32_t cur = decl_start;
        while (cur < decl_end)
        {
            uint32_t hdr_end = 0u;
            const uint32_t item_end = wf_opt_decl_item_end(eng->tile, cur, decl_end, &hdr_end);
            WfOptDeclParsed dp;
            wf_opt_parse_declarator_with_spec(eng, &opt->stream_spec, cur, hdr_end, &dp);
            if (dp.ok && dp.name_id != 0u)
            {
                if (BUSTER_UNLIKELY(opt->stream_spec.has_typeof ||
                                    (dp.name_id <= eng->ident_count && wf_ident_code(eng, dp.name_id) != 0u)))
                {
                    dp.full_ty = wf_opt_refine_ident_volatile_cold(eng, dp.name_id, dp.full_ty, opt->stream_spec.has_typeof);
                }
                const uint32_t aidx = wf_opt_record_attr(opt, &dp.attr);
                wf_opt_set_ident_meta(eng, dp.name_id, dp.full_ty, dp.attr.flags, aidx);
            }
            if (item_end >= decl_end || kinds[item_end] != WF_TOK_COMMA)
            {
                break;
            }
            cur = item_end + 1u;
        }
    }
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

// Capture a defined function persistently into WfOptUnitStore (Opt-1.2 + Opt-1.3).
// Copies packed 5 B/tok body (64B-aligned with zero tail sentinel for in-place AVX-512 replay),
// source-line spans, parameter WfOptTypes + symbol IDs, return WfOptType, attributes,
// definition-time pragma/FP state, and the place of its names in the log.
static bool wf_opt_capture_fn_cold(
    WfEngine* eng, uint32_t decl_start, uint32_t name_id, uint32_t wf_ret_ty, uint32_t wf_fn_flags,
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
            // 1. Parse opt-only C17 header [decl_start .. body_start) for full qualifiers, fn-sig, attrs & extent contracts.
            if (BUSTER_UNLIKELY(opt->pending_decl_active != 0u))
            {
                wf_opt_materialize_ident_cold(eng, name_id);
                wf_opt_materialize_deps_in_range(eng, tile->kind, tile->data, decl_start, body_start, false);
            }
            WfOptDeclParsed dp;
            wf_opt_parse_declarator(eng, decl_start, body_start, &dp);
            WfOptTypeId opt_ret = (dp.ok && dp.is_func && dp.ret_ty != 0u)
                                      ? dp.ret_ty
                                      : wf_opt_type_from_wftype(eng, opt, wf_ret_ty);
            WfOptTypeId opt_fn_ty = dp.ok ? dp.full_ty : 0u;
            if (BUSTER_UNLIKELY(dp.has_typeof || (name_id <= eng->ident_count && wf_ident_code(eng, name_id) != 0u)))
            {
                opt_fn_ty = wf_opt_refine_ident_volatile_cold(eng, name_id, opt_fn_ty, dp.has_typeof);
                if (opt_fn_ty != 0u && opt_fn_ty < opt->type_count && opt->types[opt_fn_ty].kind == WF_OPT_TY_FUNC &&
                    opt->types[opt_fn_ty].target < opt->fn_sig_count)
                {
                    opt_ret = opt->fn_sigs[opt->types[opt_fn_ty].target].ret_ty;
                }
            }
            WfOptDeclAttr attr = dp.attr;
            if ((decl_flags & 1u) != 0u)
            {
                attr.flags |= BUSTER_WF_OPT_ATTR_STATIC;
            }
            if ((decl_flags & 2u) != 0u)
            {
                attr.flags |= BUSTER_WF_OPT_ATTR_EXTERN;
            }
            if ((decl_flags & 4u) != 0u)
            {
                attr.flags |= BUSTER_WF_OPT_ATTR_INLINE;
            }
            if (is_weak)
            {
                attr.flags |= BUSTER_WF_OPT_ATTR_WEAK;
            }
            if (keep_fn)
            {
                attr.flags |= BUSTER_WF_OPT_ATTR_USED;
            }
            const uint32_t aidx = wf_opt_record_attr(opt, &attr);
            wf_opt_set_ident_meta(eng, name_id, opt_fn_ty != 0u ? opt_fn_ty : opt_ret, attr.flags, aidx);
            // By this declaration or one before.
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

            // 4. Capture parameter symbol IDs + both WfType (for -O0 fallback) & canonical WfOptType!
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
                    WfOptTypeId poty = (dp.ok && dp.is_func && pi < dp.params.nparams && dp.params.tys[pi] != 0u)
                                           ? dp.params.tys[pi]
                                           : wf_opt_type_from_wftype(eng, opt, s->param_wf_tys[poff + pi]);
                    const WfTypeCode pcode = (WfTypeCode)(s->param_ids[poff + pi] >> BUSTER_WF_PARAM_CODE_SHIFT);
                    if (BUSTER_UNLIKELY(pcode != 0u &&
                                        (dp.params.has_typeof || poty == 0u ||
                                         (poty < opt->type_count && (opt->types[poty].meta_flags & 1u) == 0u))))
                    {
                        const WfOptTypeId voty = wf_opt_volatile_type_cold(eng, opt, wf_type_make(s->param_wf_tys[poff + pi], pcode));
                        if (voty != 0u)
                        {
                            poty = voty;
                        }
                    }
                    s->param_opt_tys[poff + pi] = poty;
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
            if (keep_fn || (attr.flags & BUSTER_WF_OPT_ATTR_USED) != 0u)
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
                .opt_ret_ty = opt_ret,
                .fn_opt_ty = opt_fn_ty,
                .wf_fn_flags = wf_fn_flags,
                // Earlier declarations count too: `static int f(int) __attribute__((noinline));`.
                .attr_flags = attr.flags | (name_id < opt->ident_meta_cap ? opt->ident_meta[name_id].attr_flags : 0u),
                .attr_idx = aidx,
                .name_mark = s->name_count,
                .fallback_ref_off = 0u,
                .fallback_ref_count = 0u,
                .flags = flags,
                .pragma_pack = body_pack,
                .pragma_visibility = body_vis,
                .fp_contract = fp_contract,
                .fenv_access = fenv_access,
                .pad0 = { 0u, 0u },
                .kr_promoted_mask = kr_promoted_mask,
                .ov_limit = wf_ov_capture_limit(eng),
            };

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
    WfOptUnitStore* const s = &opt->store;
    WfTile* const tile = eng->tile;
    const WfLinkedReading reading = wf_linked_begin(eng, fn->name_id);
    uint32_t fn_flags = fn->wf_fn_flags;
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
    const bool compat = wf_opt_check_fallback_compat(&opt->cfg, &incompat_reason);
    // Finishing the function binds its name without it. Later callers are still to take its body.
    const WfBind always = eng->binds[fn->name_id] & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT;
    bool optimized = false;
#if BUSTER_WF_OPT_CODEGEN
    const char* why = NULL;
    optimized = compat && (fn->flags & BUSTER_WF_OPT_FN_OPT_ELIGIBLE) != 0u && wf_opt_codegen_try(&wf_opt_cg, eng, fn, own_kind, own_data, &why);
    if (!optimized && why != NULL)
    {
        const char* const name = (const char*)wf_ident_ptr(eng, fn->name_id);
        const int length = (int)(eng->ident_str_len[fn->name_id] < 64u ? eng->ident_str_len[fn->name_id] : 64u);
        if (opt->cfg.opt_report)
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
        // The tokens of declarations that wait stay as they are in the tile (#6546), so functions are put together elsewhere.
        const bool apart = wf_opt_puts_apart(eng, saved_kind);
        uint8_t* const own_kind = apart ? opt->fn_kinds : saved_kind;
        uint32_t* const own_data = apart ? opt->fn_datas : saved_data;

        // Pass 1..3: Emit fallback functions unless capture_only is requested by an optimizing IR builder.
        if (!opt->cfg.capture_only)
        {
            // Pass 1: Emit all non-deferred captured functions in definition order (preserving exact linkage & ordering).
            for (uint32_t fi = 0u; fi < s->fn_count && !eng->failed; fi += 1u)
            {
                WfOptFnDesc* const fn = &s->fns[fi];
                if ((fn->flags & BUSTER_WF_OPT_FN_DEFERRED_INLINE) == 0u)
                {
                    // In unity units, unreferenced plain static non-used functions stay deferred (matching -O0). In others, those that go
                    // into their callers do.
                    const bool unreferenced = ((fn->flags & BUSTER_WF_OPT_FN_STATIC) != 0u) &&
                                              ((fn->flags & BUSTER_WF_OPT_FN_KEEP) == 0u) &&
                                              eng->ident_sym_idx[fn->name_id] == 0u;
                    bool waits = unreferenced && eng->lazy_static_fns;
#if BUSTER_WF_OPT_CODEGEN
                    waits = waits || (unreferenced && wf_opt_codegen_waits(&wf_opt_cg, eng, fn, own_kind, own_data));
#endif
                    if (waits)
                    {
                        fn->flags |= BUSTER_WF_OPT_FN_DEFERRED_INLINE;
                    }
                    else
                    {
                        wf_opt_lower_captured_fallback_fn(eng, fn, own_kind, own_data);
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
                        wf_opt_lower_captured_fallback_fn(eng, fn, own_kind, own_data);
                    }
#if BUSTER_WF_OPT_CODEGEN
                    else if (rest && sid == 0u && wf_opt_codegen_is_left(&wf_opt_cg, fn))
                    {
                        progress = true;
                        (void)wf_opt_names_for(eng, fi);
                        wf_opt_codegen_check_left(&wf_opt_cg, eng, fn, own_kind, own_data);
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
        opt->stats.type_count = opt->type_count > 0u ? (opt->type_count - 1u) : 0u;
        opt->stats.fn_sig_count = opt->fn_sig_count > 0u ? (opt->fn_sig_count - 1u) : 0u;
        opt->stats.attr_count = opt->attr_count > 0u ? (opt->attr_count - 1u) : 0u;
        opt->stats.tok_bytes_used = (uint64_t)s->tok_kind_used + (uint64_t)s->tok_data_used * 4u;
        opt->stats.capture_total_bytes =
            opt->stats.tok_bytes_used +
            (uint64_t)s->fn_count * sizeof(WfOptFnDesc) +
            (uint64_t)s->param_used * 3u * sizeof(uint32_t) +
            (uint64_t)s->line_span_used * sizeof(WfOptLineSpan) +
            (uint64_t)s->name_count * sizeof(WfOptNameLog) +
            (uint64_t)s->fallback_ref_used * sizeof(uint32_t) +
            (uint64_t)opt->type_count * sizeof(WfOptType) +
            (uint64_t)opt->fn_sig_count * sizeof(WfOptFnSig) +
            (uint64_t)opt->fn_sig_param_used * sizeof(WfOptTypeId) +
            (uint64_t)opt->attr_count * sizeof(WfOptDeclAttr) +
            (uint64_t)opt->str_used;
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
                "types=%u fn_sigs=%u attrs=%u fallback_fns=%u fallback_refs=%u tok_bytes=%llu total_bytes=%llu\n",
                st->captured_fns, st->captured_deferred_fns, st->captured_body_toks, st->captured_params,
                st->captured_line_spans, st->name_log_entries, (unsigned long long)st->name_swaps, st->type_count, st->fn_sig_count,
                st->attr_count, st->fallback_fns, st->fallback_refs_total,
                (unsigned long long)st->tok_bytes_used, (unsigned long long)st->capture_total_bytes);
    }
}
