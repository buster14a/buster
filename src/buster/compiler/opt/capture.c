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
            // CX16 has no macro: __GCC_HAVE_SYNC_COMPARE_AND_SWAP_16 promises a __sync builtin that is refused (#5611).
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
static uint32_t wf_opt_pragma_stdc_code_cold(const WfEngine* eng, uint64_t p, uint64_t next)
{
    uint32_t code = 0u;
    const uint8_t* const src = eng->src;
    p = wf_pp_skip_ws(src, p, next);
    const uint64_t ks = p;
    while (p < next && wf_pp_is_ident_cont(src[p]))
    {
        p += 1u;
    }
    const uint32_t klen = (uint32_t)(p - ks);
    uint32_t which = 0u;
    if (klen == 11u && memcmp(src + ks, "FP_CONTRACT", 11u) == 0)
    {
        which = BUSTER_WF_OPT_STDC_FP_CONTRACT;
    }
    else if (klen == 11u && memcmp(src + ks, "FENV_ACCESS", 11u) == 0)
    {
        which = BUSTER_WF_OPT_STDC_FENV_ACCESS;
    }
    else if (klen == 16u && memcmp(src + ks, "CX_LIMITED_RANGE", 16u) == 0)
    {
        which = BUSTER_WF_OPT_STDC_CX_LIMITED;
    }
    if (which != 0u)
    {
        p = wf_pp_skip_ws(src, p, next);
        const uint64_t vs = p;
        while (p < next && wf_pp_is_ident_cont(src[p]))
        {
            p += 1u;
        }
        const uint32_t vlen = (uint32_t)(p - vs);
        uint32_t val = UINT32_MAX;
        if (vlen == 2u && memcmp(src + vs, "ON", 2u) == 0)
        {
            val = BUSTER_WF_OPT_STDC_VAL_ON;
        }
        else if (vlen == 3u && memcmp(src + vs, "OFF", 3u) == 0)
        {
            val = BUSTER_WF_OPT_STDC_VAL_OFF;
        }
        else if (vlen == 7u && memcmp(src + vs, "DEFAULT", 7u) == 0)
        {
            val = BUSTER_WF_OPT_STDC_VAL_DEFAULT;
        }
        if (val != UINT32_MAX)
        {
            code = BUSTER_WF_PRAGMA_OPT_STDC_BIT | which | (val << 2);
        }
    }
    return code;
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
BUSTER_WF_COLD
static uint32_t wf_opt_wide_class_cold(WfEngine* eng, uint32_t sid, bool* in_array)
{
    typedef struct WfOptWideFrame WfOptWideFrame;
    struct WfOptWideFrame
    {
        uint32_t field;
        uint32_t off;
    };
    WfOptWideFrame stack[32]; // the next member of each open struct, and where the struct is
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
        if (!have_item)
        {
            WfOptWideFrame* const top = &stack[depth - 1u];
            if (top->field == 0u)
            {
                depth -= 1u;
            }
            else
            {
                const WfStructField* const sf = &eng->struct_fields[top->field];
                top->field = sf->next_field;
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
                item = ai.elem_type;
                have_item = ai.elem_count != 0u && ai.total_bytes != 0u;
                // More than one element has to be inside the first eightbyte, where all have the first one's class.
                fits = !have_item || ai.elem_count == 1u || off + ai.total_bytes <= 8u;
                *in_array = *in_array || (have_item && ai.total_bytes > 16u);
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
                const WfStructInfo si = eng->structs[id];
                if (si.is_vector)
                {
                    // One of 4 bytes or fewer is INTEGER, one of a single double is MEMORY (#6048), and of __int128 lanes only
                    // 16 bytes go in a register.
                    const uint32_t lane = wf_vec_elem_ty(eng, item);
                    fits = si.size == 0u || (off == 0u && (si.size == 8u ? !wf_ty_is_f64(lane) : si.size == 16u || (si.size > 16u && !wf_ty_is_i128(lane))));
                    whole = whole || (fits && si.size == size);
                }
                else if (wf_si_is_complex(&si))
                {
                    fits = si.size == 8u && off == 0u; // float _Complex
                }
                else if (si.size != 0u && si.first_field != 0u)
                {
                    fits = depth < 32u;
                    if (fits)
                    {
                        stack[depth] = (WfOptWideFrame){
                            .field = si.first_field,
                            .off = off,
                        };
                        depth += 1u;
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
    return fits && whole ? WF_SYSV_WIDE : WF_SYSV_MEMORY;
}

// ---------------------------------------------------------------------------
// 3. Opt Arena Allocation & Lifecycle (Opt-1.2)
// ---------------------------------------------------------------------------

static inline size_t wf_opt_align_up(size_t off, size_t align)
{
    return (off + (align - 1u)) & ~(align - 1u);
}

BUSTER_WF_COLD
static bool wf_opt_init_cold(WfEngine* eng, WfOptCtx* opt, const WfOptCfg* cfg)
{
    bool ok = true;
    memset(opt, 0, sizeof(*opt));
    opt->cfg = *cfg;
    opt->cfg.isa_mask = wf_opt_resolve_isa_mask_cold(&opt->cfg);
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
    opt->type_cap = BUSTER_WF_OPT_MAX_TYPES;
    opt->type_hash_cap = BUSTER_WF_OPT_TYPE_HASH_INIT;
    opt->fn_sig_cap = BUSTER_WF_OPT_MAX_FN_SIGS;
    opt->attr_cap = BUSTER_WF_OPT_MAX_ATTRS;
    opt->ident_meta_cap = BUSTER_WF_MAX_IDENTS;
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
    off = wf_opt_align_up(off + (size_t)s->param_cap * 2u * sizeof(uint32_t), 4096u);
    const size_t off_param_notes = off;
    off = wf_opt_align_up(off + (size_t)s->param_cap * sizeof(WfParamNote), 4096u);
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
    off = wf_opt_align_up(off + (size_t)BUSTER_WF_OPT_MAX_TYPE_NOTES * sizeof(WfOptTypeNote), 4096u);
    const size_t off_attrs = off;
    off = wf_opt_align_up(off + (size_t)opt->attr_cap * sizeof(WfDeclAttr), 4096u);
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

    // A chain can be as long as the table of types it builds. Reserve it here
    // and touch just the pages needed for the deepest type actually used.
    const size_t off_steps = off;
    off = wf_opt_align_up(off + (size_t)opt->type_cap * sizeof(WfOptTypeStep), 4096u);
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
        eng->decl_param_notes = (WfParamNote*)(base + off_param_notes);
        s->line_spans = (WfOptLineSpan*)(base + off_lines);
        s->name_log = (WfOptNameLog*)(base + off_nlog);
        s->name_is = base + off_nis;
        s->name_fn = BUSTER_WF_OPT_NAMES_END;
        s->fallback_refs = (uint32_t*)(base + off_frefs);
        opt->types = (WfOptType*)(base + off_types);
        opt->type_steps = (WfOptTypeStep*)(base + off_steps);
        opt->type_hash = (uint32_t*)(base + off_thash);
        opt->fn_sigs = (WfOptFnSig*)(base + off_fsigs);
        opt->type_notes = (WfOptTypeNote*)(base + off_fsigp);
        eng->decl_attrs = (WfDeclAttr*)(base + off_attrs);
        opt->ident_meta = (WfOptIdentMeta*)(base + off_imeta);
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
        opt->initialized = true;
        eng->opt = opt;
    }
    return ok;
}

#if BUSTER_WF_OPT_CODEGEN
typedef struct WfOptCodegen WfOptCodegen;
static WfOptCodegen wf_opt_cg;
static bool wf_opt_codegen_try(WfOptCodegen* cg, WfEngine* eng, WfOptFnDesc* fn, const char** why);
static void wf_opt_codegen_check_left(WfOptCodegen* cg, WfEngine* eng, const WfOptFnDesc* fn);
static bool wf_opt_codegen_is_left(const WfOptCodegen* cg, const WfOptFnDesc* fn);
static bool wf_opt_codegen_waits(WfOptCodegen* cg, WfEngine* eng, WfOptFnDesc* fn);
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
        eng->decl_attrs = NULL;
        eng->decl_param_notes = NULL;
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
    if ((m->tag_id | m->opt_ty | m->tbaa_class | m->attr_flags | m->align | m->is_union | m->is_packed | m->fields_captured | m->qualified_fields) == 0u &&
        opt->dirty_struct_count < opt->struct_meta_cap)
    {
        opt->dirty_structs[opt->dirty_struct_count++] = sid;
    }
}

static inline void wf_opt_touch_field(WfOptCtx* opt, uint32_t fi)
{
    const WfOptFieldMeta* const m = &opt->field_meta[fi];
    if ((m->opt_ty | m->attr_flags | m->align | m->param_quals) == 0u &&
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
            memset(opt->ident_meta, 0, (size_t)opt->ident_meta_cap * sizeof(WfOptIdentMeta));
        }
        if (opt->dirty_struct_count < opt->struct_meta_cap)
        {
            for (uint32_t i = 0u; i < opt->dirty_struct_count; i += 1u)
            {
                opt->struct_meta[opt->dirty_structs[i]] = (WfOptStructMeta){ 0 };
            }
        }
        else
        {
            memset(opt->struct_meta, 0, (size_t)opt->struct_meta_cap * sizeof(WfOptStructMeta));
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
            memset(opt->field_meta, 0, (size_t)opt->field_meta_cap * sizeof(WfOptFieldMeta));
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
        s->tok_kind_used = 0u;
        s->tok_data_used = 0u;
        s->tok_longest = 0u;
        s->fn_count = 0u;
        s->always_inline = false;
        s->weak_in_body = false;
        s->param_used = 0u;
        s->param_notes_used = 0u;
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
        opt->type_notes_used = 0u;
        eng->decl_attr = (WfDeclAttr){ 0 };
        eng->decl_spec_attr = (WfDeclAttr){ 0 };
        opt->attr_count = 1u;
        opt->id_atomic = 0u;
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

static WfOptTypeId wf_opt_intern_type(WfOptCtx* opt, WfOptType t);

static void wf_opt_begin_unit_cold(WfEngine* eng)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && opt->initialized && opt->cfg.opt_active)
    {
        opt->capture_active = (opt->cfg.opt_level != WF_OPT_O0 || opt->cfg.force_capture);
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
            // Cache `_Atomic` identifier ID once per unit (zero change to -O0 wf_keywords[]).
            opt->id_atomic = wf_intern_str_cold(eng, (const uint8_t*)"_Atomic", 7u);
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
        [WF_OPT_TY_VECTOR] = BUSTER_WF_TBAA_VECTOR,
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
            // A vector's lane may be a character type. Its universal alias
            // class is meaningful even though it is numbered zero.
            if ((t.kind == WF_OPT_TY_ARRAY || t.kind == WF_OPT_TY_VECTOR) && t.target != 0u && t.target < opt->type_count)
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
    const WfOptType t = {
        .kind = WF_OPT_TY_ARRAY,
        .quals = 0u,
        .flags = 0u,
        .meta_flags = 0u,
        .target = elem,
        .aux = count,
        .tbaa_class = 0u,
        .align = 0u,
    };
    return wf_opt_intern_type(opt, t);
}

static inline WfOptTypeId wf_opt_add_quals(WfOptCtx* opt, WfOptTypeId base, uint8_t quals, uint8_t flags, uint32_t align)
{
    WfOptTypeId result = base;
    if (base != 0u && base < opt->type_count && (quals != 0u || flags != 0u || align != 0u))
    {
        if (quals == BUSTER_WF_OPT_Q_CONST && flags == 0u && align == 0u)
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

// A function keeps the frontend's signature number. Its arguments can themselves be functions
// with long argument lists. Translate an argument only if a consumer asks for that argument.
static WfOptTypeId wf_opt_make_func(WfEngine* eng, WfOptTypeId ret, uint32_t source, uint32_t plain_count, bool open, uint32_t quals)
{
    WfOptCtx* const opt = eng->opt;
    WfOptTypeId result = 0u;
    // An open declaration and a definition with an empty list have distinct
    // binding numbers. Neither number indexes the signature table.
    const bool indexed = !open && plain_count == 0u;
    if (ret != 0u && indexed && source > eng->fn_sig_count)
    {
        wf_fail_cold(eng, "invalid function signature in optimizer capture");
    }
    else if (ret != 0u && opt->fn_sig_count < opt->fn_sig_cap && opt->type_count < opt->type_cap)
    {
        const WfFnSig* const sig = indexed && source != 0u ? &eng->fn_sigs[source] : NULL;
        const uint32_t count = sig != NULL ? sig->nparams : plain_count;
        const bool variadic = sig != NULL && wf_fn_sig_is_variadic(sig);
        const uint32_t number = opt->fn_sig_count++;
        opt->fn_sigs[number] = (WfOptFnSig){
            .ret_ty = ret,
            .source = source,
            .nparams = (uint16_t)count,
            .is_variadic = variadic,
            .is_kr = open,
            .param_quals = quals,
        };
        result = opt->type_count++;
        opt->types[result] = (WfOptType){
            .kind = WF_OPT_TY_FUNC,
            .flags = variadic ? BUSTER_WF_OPT_TF_VARIADIC : 0u,
            .meta_flags = 1u,
            .target = number,
            .aux = count,
        };
    }
    else if (ret != 0u)
    {
        wf_fail_cold(eng, "too many function types for optimizer capture");
    }
    return result;
}

static inline uint8_t wf_opt_quals(WfTypeCode code)
{
    return (uint8_t)(((code & BUSTER_WF_TYPE_CONST) != 0u ? BUSTER_WF_OPT_Q_CONST : 0u) |
                     ((code & BUSTER_WF_TYPE_VOLATILE) != 0u ? BUSTER_WF_OPT_Q_VOLATILE : 0u) |
                     ((code & BUSTER_WF_TYPE_RESTRICT) != 0u ? BUSTER_WF_OPT_Q_RESTRICT : 0u));
}

// CHAR and LONG_LONG share their words with other types. The frontend's code distinguishes them.
static inline uint8_t wf_opt_scalar_kind(WfType t)
{
    const bool uns = (t.word & BUSTER_WF_TY_UNSIGNED) != 0u;
    uint8_t kind;
    if (t.word == BUSTER_WF_TY_VOID)
    {
        kind = WF_OPT_TY_VOID;
    }
    else if (wf_ty_is_ldouble(t.word))
    {
        kind = WF_OPT_TY_LDOUBLE;
    }
    else if (wf_ty_is_float(t.word))
    {
        kind = wf_ty_is_f64(t.word) ? WF_OPT_TY_DOUBLE : WF_OPT_TY_FLOAT;
    }
    else
    {
        static const uint8_t kinds[] = {
            [WF_RANK_BOOL] = WF_OPT_TY_BOOL,
            [WF_RANK_CHAR] = WF_OPT_TY_SCHAR,
            [WF_RANK_SHORT] = WF_OPT_TY_SHORT,
            [WF_RANK_INT] = WF_OPT_TY_INT,
            [WF_RANK_LONG] = WF_OPT_TY_LONG,
            [WF_RANK_LONG_LONG] = WF_OPT_TY_LLONG,
            [WF_RANK_INT128] = WF_OPT_TY_INT128,
        };
        const WfRank rank = wf_type_rank(t);
        kind = kinds[rank] + (uns && rank != WF_RANK_BOOL);
        if (rank == WF_RANK_CHAR && !uns && (t.code & BUSTER_WF_TYPE_MARK) == 0u)
        {
            kind = WF_OPT_TY_CHAR;
        }
    }
    return kind;
}

// A single may_alias typedef fits in the declaration. For a pointer typedef
// carrying its own may_alias as well, retain the inherited layers too.
#define BUSTER_WF_OPT_ALIAS_LIST (UINT32_C(1) << 31)
_Static_assert(BUSTER_WF_TY_MASK + 1u < BUSTER_WF_OPT_ALIAS_LIST, "a type word never denotes a list");

static uint32_t wf_opt_alias_layer(WfEngine* eng, uint32_t word, uint32_t inherited)
{
    WfOptCtx* const opt = eng->opt;
    uint32_t result = word + 1u;
    if (inherited != 0u && inherited != result)
    {
        if (opt->type_notes_used == BUSTER_WF_OPT_MAX_TYPE_NOTES)
        {
            wf_fail_cold(eng, "too many type notes for optimizer capture");
        }
        else
        {
            opt->type_notes[opt->type_notes_used] = (WfOptTypeNote){
                .alias.previous = inherited,
                .alias.word = result,
            };
            result = BUSTER_WF_OPT_ALIAS_LIST | opt->type_notes_used;
            opt->type_notes_used += 1u;
        }
    }
    return result;
}

// The inferred type can start partway down the chain, as in typeof(*p).
// _Atomic can change the word. An array behind a pointer keeps its array
// number despite the pointer marker in its word.
static bool wf_opt_alias_matches(const WfOptCtx* opt, uint32_t aliases, uint32_t original, uint32_t word, bool array)
{
    bool match = false;
    while (aliases != 0u && !match)
    {
        uint32_t key = aliases;
        if ((aliases & BUSTER_WF_OPT_ALIAS_LIST) != 0u)
        {
            const WfOptTypeNote* const note = &opt->type_notes[aliases & ~BUSTER_WF_OPT_ALIAS_LIST];
            key = note->alias.word;
            aliases = note->alias.previous;
        }
        else
        {
            aliases = 0u;
        }
        const uint32_t alias = key - 1u;
        match = alias == original || alias == word ||
                (array && (alias & BUSTER_WF_TY_ARRAY) != 0u && wf_ty_arr_id(alias) == wf_ty_arr_id(word));
    }
    return match;
}

// Only the result edge of a function type is traversed here. Records stop at their identity,
// so a pointer to a record never causes the frontend to read the record's deferred body.
static WfOptTypeId wf_opt_project_cold(WfEngine* eng, WfType t, uint32_t param_quals, uint32_t alias_word)
{
    WfOptCtx* const opt = eng->opt;
    WfOptTypeStep* const steps = opt->type_steps;
    uint32_t n = 0u;
    WfOptTypeId result = 0u;
    bool element_alias = false;
    for (;;)
    {
        WfOptTypeStep step = { 0 };
        const uint32_t original = t.word;
        const bool array = wf_type_is_array(t);
        if (!array)
        {
            step.quals = wf_opt_quals(wf_type_own_quals(eng, t.code));
            if (wf_type_kind(eng, t) == WF_ROW_QUALIFIED)
            {
                t = wf_type_row_part(eng, wf_type_row_of(eng, t.code));
            }
        }
        if (wf_type_kind(eng, t) == WF_ROW_ALIGNED)
        {
            const WfTypeRow* const row = wf_type_row_of(eng, t.code);
            step.align = row->number;
            t = wf_type_row_part(eng, row);
        }
        if (wf_type_kind(eng, t) == WF_ROW_ATOMIC)
        {
            step.quals |= BUSTER_WF_OPT_Q_ATOMIC;
            t = wf_type_row_part(eng, wf_type_row_of(eng, t.code));
        }
        else if (wf_ty_is_atomic(t.word) || wf_ty_is_atomic_pointer(t.word))
        {
            step.quals |= BUSTER_WF_OPT_Q_ATOMIC;
            t.word = wf_ty_unatomic(eng, t.word);
        }
        if (BUSTER_UNLIKELY(alias_word != 0u))
        {
            const bool alias = element_alias || wf_opt_alias_matches(opt, alias_word, original, t.word, array);
            step.flags = alias ? BUSTER_WF_OPT_TF_MAY_ALIAS : 0u;
            element_alias = alias && array;
        }
        if (array)
        {
            const uint32_t id = wf_ty_arr_id(t.word);
            const uint32_t count = eng->arr_info[id].elem_count;
            step.kind = WF_OPT_TY_ARRAY;
            step.number = wf_count_varies(count) ? 0u : count;
            t = wf_type_element(eng, t);
        }
        else if (wf_type_is_pointer(t))
        {
            step.kind = WF_OPT_TY_POINTER;
            t = wf_type_target(eng, t);
        }
        else if (wf_ty_is_fn_type(t.word))
        {
            step.kind = WF_OPT_TY_FUNC;
            step.number = (t.word & BUSTER_WF_TY_ID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
            t = wf_type_result(eng, t);
        }
        else
        {
            if (wf_type_kind(eng, t) == WF_ROW_ENUM)
            {
                const WfOptType type = {
                    .kind = WF_OPT_TY_ENUM,
                    .flags = (t.word & BUSTER_WF_TY_UNSIGNED) != 0u ? BUSTER_WF_OPT_TF_ENUM_UNSIGNED : 0u,
                    .target = t.code & BUSTER_WF_TYPE_NUMBER_MASK,
                };
                result = wf_opt_intern_type(opt, type);
            }
            else if ((t.word & BUSTER_WF_TY_STRUCT) == 0u)
            {
                result = opt->prim_ty[wf_opt_scalar_kind(t)];
            }
            else if (wf_ty_is_complex(eng, t.word))
            {
                const uint32_t lane = wf_complex_elem_ty(eng, t.word);
                const uint8_t kind = wf_ty_is_ldouble(lane) ? WF_OPT_TY_COMPLEX_LDOUBLE : wf_ty_is_f64(lane) ? WF_OPT_TY_COMPLEX_DOUBLE : WF_OPT_TY_COMPLEX_FLOAT;
                result = opt->prim_ty[kind];
            }
            else if (wf_ty_is_vector(eng, t.word))
            {
                const WfType lane = wf_type_make(wf_vec_elem_ty(eng, t.word), wf_type_lane_code(eng, t));
                const WfOptType type = {
                    .kind = WF_OPT_TY_VECTOR,
                    .target = opt->prim_ty[wf_opt_scalar_kind(lane)],
                    .aux = wf_type_byte_size(eng, t.word),
                };
                result = wf_opt_intern_type(opt, type);
            }
            else
            {
                const uint32_t sid = (t.word & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
                if (sid < opt->struct_meta_cap)
                {
                    WfOptStructMeta* const m = &opt->struct_meta[sid];
                    if (m->opt_ty == 0u)
                    {
                        const WfOptType type = {
                            .kind = m->is_union ? WF_OPT_TY_UNION : WF_OPT_TY_STRUCT,
                            .flags = (m->is_packed ? BUSTER_WF_OPT_TF_PACKED : 0u) |
                                     ((m->attr_flags & BUSTER_WF_DECL_MAY_ALIAS) != 0u ? BUSTER_WF_OPT_TF_MAY_ALIAS : 0u),
                            .target = sid,
                            .aux = m->tag_id,
                            .tbaa_class = m->tbaa_class,
                            .align = m->align,
                        };
                        wf_opt_touch_struct(opt, sid);
                        m->opt_ty = wf_opt_intern_type(opt, type);
                        m->tbaa_class = opt->types[m->opt_ty].tbaa_class;
                    }
                    result = m->opt_ty;
                }
            }
            result = wf_opt_add_quals(opt, result, step.quals, step.flags, step.align);
            break;
        }
        if (BUSTER_UNLIKELY(n == opt->type_cap))
        {
            wf_fail_cold(eng, "more layers in one type than optimizer types");
            break;
        }
        steps[n++] = step;
    }
    while (n > 0u && result != 0u)
    {
        const WfOptTypeStep step = steps[--n];
        if (step.kind == WF_OPT_TY_POINTER)
        {
            result = wf_opt_make_ptr(opt, result, step.quals, 0u, 0u);
        }
        else if (step.kind == WF_OPT_TY_ARRAY)
        {
            result = wf_opt_make_array(opt, result, step.number);
        }
        else
        {
            const WfArrayInfo* const d = &eng->arr_info[step.number];
            uint32_t q = param_quals;
            while (q != 0u && opt->type_notes[q - 1u].callback.descriptor != step.number)
            {
                q = opt->type_notes[q - 1u].callback.previous;
            }
            if (q != 0u && opt->type_notes[q - 1u].callback.parameter == BUSTER_WF_OPT_RESULT_QUAL)
            {
                const uint32_t own = _pdep_u32(opt->type_notes[q - 1u].callback.quals, BUSTER_WF_TYPE_OWN);
                result = wf_opt_add_quals(opt, result, wf_opt_quals(own), 0u, 0u);
            }
            result = wf_opt_make_func(eng, result, d->elem_stride, 0u, d->total_bytes == BUSTER_WF_FN_NO_PROTOTYPE, q);
        }
        if ((step.align | step.flags) != 0u)
        {
            result = wf_opt_add_quals(opt, result, 0u, step.flags, step.align);
        }
    }
    if (BUSTER_UNLIKELY(result == 0u && !eng->failed && opt->type_count == opt->type_cap))
    {
        wf_fail_cold(eng, "too many types for optimizer capture");
    }
    return result;
}

static inline WfOptTypeId wf_opt_project_decl(WfEngine* eng, WfType t, uint32_t param_quals, uint32_t alias_word)
{
    t.word = wf_ty_strip_bitfield(t.word);
    const bool scalar = (t.word & (BUSTER_WF_TY_PTR_MASK | BUSTER_WF_TY_ARRAY | BUSTER_WF_TY_STRUCT | BUSTER_WF_TY_ATOMIC)) == 0u;
    return scalar && (t.code | alias_word) == 0u ? eng->opt->prim_ty[wf_opt_scalar_kind(t)] : wf_opt_project_cold(eng, t, param_quals, alias_word);
}

static inline WfOptTypeId wf_opt_project(WfEngine* eng, WfType t)
{
    return wf_opt_project_decl(eng, t, 0u, 0u);
}

// A type queried for the volatility of an access alone conveys no alias guarantee.
// The frontend's word already carries atomicity. Follow only the object chain,
// including qualifiers on array elements, and project it only if needed.
static WfOptTypeId wf_opt_volatile_type(WfEngine* eng, WfType source)
{
    WfType t = source;
    bool vol = false;
    for (uint32_t depth = 0u; t.code != 0u || vol; depth += 1u)
    {
        const bool array = wf_type_is_array(t);
        vol |= !array && (wf_type_own_quals(eng, t.code) & BUSTER_WF_TYPE_VOLATILE) != 0u;
        if (!array && !wf_type_is_pointer(t))
        {
            break;
        }
        if (BUSTER_UNLIKELY(depth == BUSTER_WF_OPT_MAX_TYPES))
        {
            wf_fail_cold(eng, "more layers in one type than optimizer types");
            break;
        }
        t = wf_type_target(eng, t);
    }
    return vol && eng->opt != NULL ? wf_opt_project_decl(eng, source, 0u, t.word + 1u) : 0u;
}

// Even where a call has only the optimizer signature, it can use the original
// parameter word for conversion and the ABI. A caller that needs metadata can
// project this one type, including the qualifiers of the declarator.
static WfType wf_opt_sig_param(WfEngine* eng, const WfOptFnSig* sig, uint32_t index)
{
    WfType result = wf_type_make(wf_ty_void(), 0u);
    if (index < sig->nparams)
    {
        const uint32_t plain = wf_bind_fn_sig(BUSTER_WF_FUNC_PLAIN_SIG_BIT);
        const uint32_t word = (sig->source & plain) != 0u ? eng->fn_sig_ext_words[(sig->source & ~plain) + index]
                                                        : wf_fn_sig_param_word(eng, &eng->fn_sigs[sig->source], index);
        result = wf_param_word_full(eng, word);
        if (sig->param_quals != 0u)
        {
            const WfOptTypeNote* const notes = eng->opt->type_notes;
            const uint32_t descriptor = notes[sig->param_quals - 1u].callback.descriptor;
            for (uint32_t q = sig->param_quals; q != 0u; q = notes[q - 1u].callback.previous)
            {
                const WfOptParamQual* const note = &notes[q - 1u].callback;
                if (note->descriptor != descriptor || note->parameter < index)
                {
                    break;
                }
                if (note->parameter == index)
                {
                    result = wf_type_qualify(eng, result, _pdep_u32(note->quals, BUSTER_WF_TYPE_OWN));
                    break;
                }
            }
        }
    }
    return result;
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
        if (fn->lazy_proto != 0u)
        {
            const WfLazyProto lp = eng->lazy_protos[fn->lazy_proto];
            wf_opt_mark_names(s, &late, eng->lazy_tok_k + lp.tok_off, eng->lazy_tok_d + lp.tok_off, lp.tok_len);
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

// Linkage and function attributes accumulate. Type attributes belong to this declaration.
#define BUSTER_WF_OPT_TYPE_ATTRS (BUSTER_WF_DECL_MAY_ALIAS | BUSTER_WF_DECL_ALIGNED)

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
            .opt_ty = m->opt_ty,
            .bind = eng->binds[id],
            .tag = eng->tag_struct_id[id],
            .ex = (uint16_t)(eng->ident_ty_extra[id] & BUSTER_WF_TYPE_CODE_MASK),
            .proto = eng->fn_proto_idx[id],
            .attr_idx = m->attr_idx,
            .attr_flags = m->attr_flags,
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
    WfOptIdentMeta* const m = &eng->opt->ident_meta[e->id];
    const WfOptNameLog now = {
        .id = e->id,
        .align = wf_object_align_code(eng, e->id),
        .opt_ty = m->opt_ty,
        .bind = eng->binds[e->id],
        .tag = eng->tag_struct_id[e->id],
        .ex = (uint16_t)(eng->ident_ty_extra[e->id] & BUSTER_WF_TYPE_CODE_MASK),
        .proto = eng->fn_proto_idx[e->id],
        .attr_idx = m->attr_idx,
        .attr_flags = m->attr_flags,
        .before = e->before,
        .under = e->under,
    };
    const uint64_t kept = wf_opt_bind_kept(now.bind, e->bind);
    m->opt_ty = e->opt_ty;
    m->attr_idx = e->attr_idx;
    m->attr_flags = (m->attr_flags & ~BUSTER_WF_OPT_TYPE_ATTRS) | (e->attr_flags & BUSTER_WF_OPT_TYPE_ATTRS);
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
        if (fn->lazy_proto != 0u)
        {
            const WfLazyProto lp = eng->lazy_protos[fn->lazy_proto];
            wf_opt_own_names(eng, eng->lazy_tok_k + lp.tok_off, eng->lazy_tok_d + lp.tok_off, lp.tok_len);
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
    const uint32_t saved_undo = eng->undo_count;
    const uint32_t saved_tag_undo = eng->tag_undo_count;
    wf_undo_suspend_scopes(eng, saved_undo, saved_tag_undo, eng->lazy_saved_locals);
    const uint32_t was = wf_opt_names_for(eng, fi);
    wf_undo_resume_scopes(eng, saved_undo, saved_tag_undo, eng->lazy_saved_locals);
    return was;
}

// What a stored body holds that has to be looked at when it is stored.
#define BUSTER_WF_OPT_BODY_PRAGMA UINT32_C(1)
#define BUSTER_WF_OPT_BODY_ATTRIBUTE UINT32_C(2)

// Copies the N tokens of a body at KINDS and DATAS into the store at TOFF and DOFF, where BUSTER_WF_TILE_PAD more may be read and written.
// Says which of BUSTER_WF_OPT_BODY_* are among them, and gives name_top the highest identifier.
static uint32_t wf_opt_store_tokens(WfOptUnitStore* s, uint32_t toff, uint32_t doff, const uint8_t* kinds, const uint32_t* datas, uint32_t n)
{
    const __m512i ident = _mm512_set1_epi8((char)WF_TOK_IDENT);
    const __m512i pragma = _mm512_set1_epi8((char)WF_TOK_PRAGMA_PACK);
    const __m512i attribute = _mm512_set1_epi8((char)WF_TOK_KW_ATTRIBUTE);
    uint8_t* const to_kinds = s->tok_kind + toff;
    uint32_t* const to_datas = s->tok_data + doff;
    __m512i top = _mm512_setzero_si512();
    __mmask64 pragmas = 0u;
    __mmask64 attributes = 0u;
    for (uint32_t i = 0u; i < n; i += 64u)
    {
        const __mmask64 live = _bzhi_u64(UINT64_MAX, n - i < 64u ? n - i : 64u);
        const __m512i k = _mm512_loadu_si512((const void*)(kinds + i));
        const uint64_t idents = _mm512_mask_cmpeq_epi8_mask(live, k, ident);
        pragmas |= _mm512_mask_cmpeq_epi8_mask(live, k, pragma);
        attributes |= _mm512_mask_cmpeq_epi8_mask(live, k, attribute);
        _mm512_storeu_si512((void*)(to_kinds + i), k);
        for (uint32_t j = 0u; j < 64u; j += 16u)
        {
            const __m512i data = _mm512_loadu_si512((const void*)(datas + i + j));
            _mm512_storeu_si512((void*)(to_datas + i + j), data);
            top = _mm512_mask_max_epu32(top, (__mmask16)(idents >> j), top, data);
        }
    }
    s->name_top = _mm512_reduce_max_epu32(top);
    return (pragmas != 0u ? BUSTER_WF_OPT_BODY_PRAGMA : 0u) | (attributes != 0u ? BUSTER_WF_OPT_BODY_ATTRIBUTE : 0u);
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
// 6. Resolved declarations
// ---------------------------------------------------------------------------

// A prototype the frontend deferred is resolved there, once. A bound in it
// such as `a[n]` doesn't make the caller's own types variable.
static inline void wf_opt_materialize_proto(WfEngine* eng, uint32_t id)
{
    if (BUSTER_UNLIKELY(eng->fn_proto_idx[id] != 0u && wf_bind_sym_kind(eng->binds[id]) == WF_SYM_FUNC))
    {
        const bool saved_vm = eng->vm_types;
        wf_materialize_fn_proto_cold(eng, id);
        eng->vm_types = saved_vm;
    }
}

// A direct call needs only the result. It can share the same projection as
// an address-taken function without allocating an optimizer signature.
static inline WfOptTypeId wf_opt_binding_type(WfEngine* eng, uint32_t id, uint32_t word)
{
    const WfType t = wf_type_make(word, wf_ident_code(eng, id));
    const uint32_t index = eng->opt->ident_meta[id].attr_idx;
    const WfDeclAttr* const attr = &eng->decl_attrs[index];
    return index == 0u ? wf_opt_project(eng, t) : wf_opt_project_decl(eng, t, attr->param_quals, attr->alias_word);
}

// A name's type belongs to its binding. wf_opt_swap_name_cold exchanges the cache entry
// with that binding, including an empty entry if no function has used this version yet.
static WfOptTypeId wf_opt_resolve_ident_cold(WfEngine* eng, uint32_t id)
{
    WfOptCtx* const opt = eng->opt;
    WfOptIdentMeta* const m = &opt->ident_meta[id];
    WfOptTypeId type = 0u;
    const uint32_t kind = wf_bind_sym_kind(eng->binds[id]);
    if ((kind >= WF_SYM_GLOBAL_DATA && kind <= WF_SYM_TYPEDEF) || kind == WF_SYM_TLS)
    {
        wf_opt_materialize_proto(eng, id);
        const WfBind bind = eng->binds[id];
        type = wf_opt_binding_type(eng, id, wf_val_type(bind));
        if (kind == WF_SYM_FUNC)
        {
            const uint32_t plain = wf_bind_fn_has_plain_sig(bind) ? wf_bind_fn_plain_nparams(bind) : 0u;
            // A library name synthesized in a body has no file-scope prototype.
            const uint32_t source = wf_bind_fn_sig(bind);
            const bool builtin = source == 0u && eng->ident_asm_off[id] != 0u && wf_library_builtin_of(eng, id) != NULL;
            type = wf_opt_make_func(eng, type, source, plain, builtin || wf_bind_fn_is_open(eng, bind), 0u);
        }
        else if ((m->attr_flags & BUSTER_WF_OPT_TYPE_ATTRS) != 0u)
        {
            const WfDeclAttr* const attr = &eng->decl_attrs[m->attr_idx];
            const uint8_t alias = attr->alias_word == 0u && (m->attr_flags & BUSTER_WF_DECL_MAY_ALIAS) != 0u ? BUSTER_WF_OPT_TF_MAY_ALIAS : 0u;
            type = wf_opt_add_quals(opt, type, 0u, alias, attr->align);
        }
        wf_opt_touch_ident(opt, id);
        m->opt_ty = type;
    }
    return type;
}

static inline WfOptTypeId wf_opt_ident_type(WfEngine* eng, uint32_t id)
{
    WfOptCtx* const opt = eng->opt;
    WfOptTypeId type = 0u;
    if (opt != NULL && id < opt->ident_meta_cap)
    {
        const WfOptTypeId saved = opt->ident_meta[id].opt_ty;
        type = saved != 0u ? saved : wf_opt_resolve_ident_cold(eng, id);
    }
    return type;
}

static WfOptTypeId wf_opt_resolve_field_cold(WfEngine* eng, uint32_t fi)
{
    WfOptCtx* const opt = eng->opt;
    const WfStructField* const f = &eng->struct_fields[fi];
    WfOptFieldMeta* const m = &opt->field_meta[fi];
    const WfType t = wf_type_make(wf_ty_strip_bitfield(f->field_type), f->bf_meta >> BUSTER_WF_FIELD_CODE_SHIFT);
    const bool promoted = (m->attr_flags & BUSTER_WF_DECL_PROMOTED) != 0u;
    const WfOptTypeId base = promoted ? wf_opt_volatile_type(eng, t) : wf_opt_project_decl(eng, t, m->param_quals, m->alias_word);
    const uint8_t alias = promoted || (m->alias_word == 0u && (m->attr_flags & BUSTER_WF_DECL_MAY_ALIAS) != 0u) ? BUSTER_WF_OPT_TF_MAY_ALIAS : 0u;
    wf_opt_touch_field(opt, fi);
    m->opt_ty = wf_opt_add_quals(opt, base, 0u, alias, m->align);
    return m->opt_ty;
}

static inline WfOptTypeId wf_opt_field_type(WfEngine* eng, uint32_t fi)
{
    WfOptCtx* const opt = eng->opt;
    WfOptTypeId type = 0u;
    if (fi != 0u && fi <= eng->struct_field_count && fi < opt->field_meta_cap)
    {
        const WfOptTypeId saved = opt->field_meta[fi].opt_ty;
        type = saved != 0u ? saved : wf_opt_resolve_field_cold(eng, fi);
    }
    return type;
}

static void wf_opt_note_record(WfEngine* eng, uint32_t sid, uint32_t tag, bool is_union, bool packed, uint32_t align, bool outer_body)
{
    WfOptCtx* const opt = eng->opt;
    if (wf_opt_should_capture(eng) && sid != 0u && sid < opt->struct_meta_cap)
    {
        WfOptStructMeta* const m = &opt->struct_meta[sid];
        wf_opt_touch_struct(opt, sid);
        m->tag_id = tag != 0u ? tag : m->tag_id;
        m->is_union = is_union;
        m->attr_flags |= eng->decl_attr.flags & BUSTER_WF_DECL_MAY_ALIAS;
        // The established alias class for an untagged file-scope record is shared.
        // Its type still carries its unique record number.
        if (!outer_body && m->tag_id == 0u && eng->local_scope_depth == 0u)
        {
            m->tbaa_class = BUSTER_WF_TBAA_RECORD_BASE;
        }
        // A pointer can be the first request for a record. Its explicit attributes
        // are known even if the frontend has left the member list for later.
        m->is_packed |= packed;
        m->align = align > m->align ? align : m->align;
        m->fields_captured |= outer_body;
    }
}

// Members already have stable numbers. Only write a side entry for information outside WfStructField.
static inline void wf_opt_note_field(WfEngine* eng, uint32_t sid, uint32_t fi)
{
    WfOptCtx* const opt = eng->opt;
    if (wf_opt_should_capture(eng) && fi < opt->field_meta_cap)
    {
        const WfStructField* const field = &eng->struct_fields[fi];
        const WfTypeCode code = field->bf_meta >> BUSTER_WF_FIELD_CODE_SHIFT;
        const uint32_t word = wf_ty_strip_bitfield(field->field_type);
        if (BUSTER_UNLIKELY((code & (BUSTER_WF_TYPE_ROW | 15u)) != 0u || wf_ty_is_atomic(word) ||
                            wf_ty_is_atomic_pointer(word) || wf_ty_is_atomic_pointee_ptr(word)))
        {
            wf_opt_touch_struct(opt, sid);
            opt->struct_meta[sid].qualified_fields = true;
        }
        const WfDeclAttr* const a = &eng->decl_attr;
        if (BUSTER_UNLIKELY((a->flags | a->param_quals) != 0u))
        {
            wf_opt_touch_field(opt, fi);
            opt->field_meta[fi] = (WfOptFieldMeta){
                .attr_flags = a->flags,
                .align = a->align,
                .param_quals = a->param_quals,
                .alias_word = (a->flags & BUSTER_WF_DECL_ALIAS_HERE) != 0u ? wf_opt_alias_layer(eng, word, a->alias_word) : a->alias_word,
            };
        }
    }
}

// The attributes of earlier declarations still apply. The type stays unmaterialized.
static uint32_t wf_opt_note_decl(WfEngine* eng, uint32_t id, const WfDeclAttr* attr)
{
    WfOptCtx* const opt = eng->opt;
    uint32_t idx = id < opt->ident_meta_cap ? opt->ident_meta[id].attr_idx : 0u;
    if ((attr->flags | attr->param_quals) != 0u && id < opt->ident_meta_cap)
    {
        WfOptIdentMeta* const m = &opt->ident_meta[id];
        // Even when the underlying C type is compatible, the declarator may have
        // added a qualifier or an alignment that an earlier function did not see.
        if ((attr->flags & BUSTER_WF_OPT_TYPE_ATTRS) != 0u || attr->param_quals != 0u)
        {
            wf_opt_name_changes(eng, id);
        }
        wf_opt_touch_ident(opt, id);
        m->attr_flags |= attr->flags;
        if ((attr->align | attr->section_id | attr->target_id | attr->param_quals | attr->alias_word) != 0u)
        {
            // A definition keeps its own snapshot. Another declaration can add a
            // different attribute without losing the first one's target or alignment.
            const WfDeclAttr* const old = &eng->decl_attrs[idx];
            uint32_t aliases = attr->alias_word != 0u ? attr->alias_word : old->alias_word;
            if (BUSTER_UNLIKELY((attr->flags & BUSTER_WF_DECL_ALIAS_HERE) != 0u && aliases != 0u))
            {
                aliases = wf_opt_alias_layer(eng, wf_val_type(eng->binds[id]), aliases);
            }
            const WfDeclAttr combined = {
                .flags = m->attr_flags,
                .align = attr->align > old->align ? attr->align : old->align,
                .section_id = attr->section_id != 0u ? attr->section_id : old->section_id,
                .target_id = attr->target_id != 0u ? attr->target_id : old->target_id,
                .param_quals = attr->param_quals != 0u ? attr->param_quals : old->param_quals,
                .alias_word = aliases,
            };
            if (old->align != combined.align || old->section_id != combined.section_id ||
                old->target_id != combined.target_id || old->param_quals != combined.param_quals || old->alias_word != combined.alias_word)
            {
                if (opt->attr_count < opt->attr_cap)
                {
                    idx = opt->attr_count++;
                    eng->decl_attrs[idx] = combined;
                    m->attr_idx = idx;
                }
                else
                {
                    wf_fail_cold(eng, "too many optimizer declaration attributes");
                }
            }
        }
    }
    return idx;
}

static inline void wf_opt_note_file(WfEngine* eng, uint32_t id)
{
    WfOptCtx* const opt = eng->opt;
    if (opt != NULL && BUSTER_UNLIKELY((eng->decl_attr.flags | eng->decl_attr.param_quals) != 0u) &&
        opt->capture_active && !opt->unit_finished && eng->local_scope_depth == 0u)
    {
        (void)wf_opt_note_decl(eng, id, &eng->decl_attr);
    }
}

static inline void wf_opt_use_typedef(const WfEngine* eng, uint32_t id, WfDeclAttr* attr)
{
    WfOptCtx* const opt = eng->opt;
    if (wf_opt_should_capture(eng) && id < opt->ident_meta_cap)
    {
        const WfOptIdentMeta* const m = &opt->ident_meta[id];
        if (m->attr_idx != 0u)
        {
            const WfDeclAttr* const source = &eng->decl_attrs[m->attr_idx];
            attr->param_quals = source->param_quals;
            attr->alias_word = source->alias_word;
        }
        if (BUSTER_UNLIKELY((m->attr_flags & BUSTER_WF_DECL_MAY_ALIAS) != 0u))
        {
            attr->flags |= BUSTER_WF_DECL_MAY_ALIAS;
            if (attr->alias_word == 0u)
            {
                attr->alias_word = wf_val_type(eng->binds[id]) + 1u;
            }
        }
    }
}

// The type of a named expression can also carry a typedef's alias rule or a
// callback's written qualifiers. Use the declaration the typer selected.
static void wf_opt_use_expr_decl(const WfEngine* eng, uint32_t source, WfDeclAttr* attr)
{
    if (source != 0u && wf_opt_should_capture(eng))
    {
        if ((source & BUSTER_WF_EXPR_FIELD) == 0u)
        {
            const uint32_t kind = wf_bind_sym_kind(eng->binds[source]);
            if ((kind >= WF_SYM_GLOBAL_DATA && kind <= WF_SYM_TYPEDEF) || kind == WF_SYM_TLS)
            {
                wf_opt_use_typedef(eng, source, attr);
            }
        }
        else
        {
            const uint32_t fi = source & ~BUSTER_WF_EXPR_FIELD;
            if (fi != 0u && fi <= eng->struct_field_count && fi < eng->opt->field_meta_cap)
            {
                const WfOptFieldMeta* const field = &eng->opt->field_meta[fi];
                attr->param_quals = field->param_quals;
                attr->alias_word = field->alias_word;
                attr->flags |= field->attr_flags & BUSTER_WF_DECL_MAY_ALIAS;
                if ((field->attr_flags & BUSTER_WF_DECL_MAY_ALIAS) != 0u && field->alias_word == 0u)
                {
                    attr->alias_word = wf_ty_strip_bitfield(eng->struct_fields[fi].field_type) + 1u;
                }
            }
        }
    }
}

// The frontend drops outer qualifiers from the result and parameter types
// (C17 6.7.6.3p5,p15). Keep them per declarator so different spellings can
// still share a C signature. The result follows the last parameter.
static void wf_opt_note_qual(WfEngine* eng, uint32_t fnptr, uint8_t parameter, uint8_t quals)
{
    WfOptCtx* const opt = eng->opt;
    if (opt->type_notes_used == BUSTER_WF_OPT_MAX_TYPE_NOTES)
    {
        wf_fail_cold(eng, "too many type notes for optimizer capture");
    }
    else
    {
        opt->type_notes[opt->type_notes_used++].callback = (WfOptParamQual){
            .previous = eng->decl_attr.param_quals,
            .descriptor = (uint16_t)wf_ty_fnptr_desc_id(fnptr),
            .parameter = parameter,
            .quals = quals,
        };
        eng->decl_attr.param_quals = opt->type_notes_used;
    }
}

static void wf_opt_note_result_quals(WfEngine* eng, uint32_t fnptr, WfTypeCode code)
{
    if (wf_opt_should_capture(eng) && fnptr != 0u)
    {
        const uint8_t quals = (uint8_t)_pext_u32(wf_type_own_quals(eng, code), BUSTER_WF_TYPE_OWN);
        if (quals != 0u)
        {
            wf_opt_note_qual(eng, fnptr, BUSTER_WF_OPT_RESULT_QUAL, quals);
        }
    }
}

static void wf_opt_note_param_quals(WfEngine* eng, uint32_t fnptr, const uint8_t* quals, uint32_t count)
{
    if (wf_opt_should_capture(eng) && fnptr != 0u)
    {
        for (uint32_t i = 0u; i < count; i += 1u)
        {
            if (quals[i] != 0u)
            {
                wf_opt_note_qual(eng, fnptr, (uint8_t)i, quals[i]);
            }
        }
    }
}

// A parameter is projected only if its definition is actually lowered. Even an
// array parameter needs no optimizer type during capture.
static WfOptTypeId wf_opt_param_type(WfEngine* eng, const WfOptFnDesc* fn, uint32_t i)
{
    WfOptCtx* const opt = eng->opt;
    const WfOptUnitStore* const s = &opt->store;
    const uint32_t at = fn->param_off + i;
    const WfType t = wf_type_make(s->param_wf_tys[at], s->param_ids[at] >> BUSTER_WF_PARAM_CODE_SHIFT);
    const WfParamNote* const note = fn->param_notes != 0u ? &eng->decl_param_notes[fn->param_notes - 1u + i] : NULL;
    WfOptTypeId type = note != NULL ? wf_opt_project_decl(eng, t, note->param_quals, note->alias_word) : wf_opt_project(eng, t);
    if (BUSTER_UNLIKELY(note != NULL))
    {
        if (note->array && type != 0u && opt->types[type].kind == WF_OPT_TY_POINTER)
        {
            const uint8_t flags = BUSTER_WF_OPT_TF_DECAYED_PARAM | (note->extent != 0u ? BUSTER_WF_OPT_TF_STATIC_EXTENT : 0u);
            type = wf_opt_make_ptr(opt, opt->types[type].target, opt->types[type].quals, flags, note->extent);
        }
        if (note->may_alias && note->alias_word == 0u)
        {
            type = wf_opt_add_quals(opt, type, 0u, BUSTER_WF_OPT_TF_MAY_ALIAS, 0u);
        }
    }
    return type;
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
    wf_take_body_pragmas_cold(eng, datas, body_start, count);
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

// Save the frontend's packed parameter words. Only declaration-specific
// facts lost in parameter adjustment need separate storage.
static uint32_t wf_opt_store_params(WfEngine* eng, const uint32_t* pids, const uint32_t* ptys, uint32_t nparams, const WfParamNotes* extras)
{
    WfOptUnitStore* const s = &eng->opt->store;
    const uint32_t poff = s->param_used;
    uint32_t notes = 0u;
    if (nparams > 0u)
    {
        memcpy(s->param_ids + poff, pids, (size_t)nparams * sizeof(uint32_t));
        memcpy(s->param_wf_tys + poff, ptys, (size_t)nparams * sizeof(uint32_t));
        if (BUSTER_UNLIKELY(extras != NULL && (extras->mask.word[0] | extras->mask.word[1]) != 0u))
        {
            notes = s->param_notes_used + 1u;
            for (uint32_t i = 0u; i < nparams; i += 1u)
            {
                const bool special = wf_param_mask_has(&extras->mask, i);
                eng->decl_param_notes[s->param_notes_used + i] = special ? extras->items[i] : (WfParamNote){ 0 };
            }
            s->param_notes_used += nparams;
        }
        s->param_used = poff + nparams;
        eng->opt->stats.captured_params += nparams;
    }
    return notes;
}

// The first use of a deferred definition, by a caller or by the body itself,
// makes the frontend's parameter words available to both.
static void wf_opt_note_lazy_params(WfEngine* eng, uint32_t definition, const WfFnParamRes* pr, uint32_t vm_list)
{
    WfOptUnitStore* const s = &eng->opt->store;
    WfOptFnDesc* const fn = &s->fns[definition - 1u];
    if (BUSTER_UNLIKELY(s->param_used + pr->nparams > s->param_cap))
    {
        wf_fail_cold(eng, "the functions of one unit have more than 262144 parameters");
    }
    else if (!eng->failed && (fn->flags & BUSTER_WF_OPT_FN_PARAMS_LAZY) != 0u)
    {
        fn->param_off = s->param_used;
        fn->nparams = pr->nparams;
        fn->param_notes = wf_opt_store_params(eng, pr->dst_pids, pr->dst_ptys, fn->nparams, pr->extras);
        fn->flags &= ~BUSTER_WF_OPT_FN_PARAMS_LAZY;
        fn->flags |= pr->is_variadic ? BUSTER_WF_OPT_FN_VARIADIC : 0u;
        fn->wf_fn_flags = (fn->nparams << 2) | (pr->has_special ? 2u : 0u) | (fn->wf_fn_flags & 1u) | vm_list;
    }
}

// A call may already have resolved this list. Conversely, when the body
// is first, resolve the prototype here too if it belongs to this definition.
static inline void wf_opt_require_params(WfEngine* eng, uint32_t fi)
{
    const WfOptFnDesc* const fn = &eng->opt->store.fns[fi];
    if (BUSTER_UNLIKELY((fn->flags & BUSTER_WF_OPT_FN_PARAMS_LAZY) != 0u))
    {
        const bool saved_vm = eng->vm_types;
        wf_read_lazy_fn_cold(eng, fn->name_id, fn->lazy_proto);
        eng->vm_types = saved_vm;
    }
}

// Capture a defined function persistently into WfOptUnitStore (Opt-1.2 + Opt-1.3).
// Copy the packed body, source lines, resolved parameter words and codes, result,
// attributes, pragma state and position in the name log. No header tokens survive here.
static bool wf_opt_capture_fn_cold(
    WfEngine* eng, const WfParamNotes* extras, uint32_t name_id, uint32_t wf_ret_ty, uint32_t wf_fn_flags,
    const uint32_t* pids, const uint32_t* ptys, uint32_t nparams, bool is_variadic,
    bool is_weak, uint32_t decl_flags, bool keep_fn, uint32_t body_start, uint32_t body_end,
    bool is_deferred_inline, uint16_t lazy_proto,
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
            WfDeclAttr attr = eng->decl_attr;
            if ((decl_flags & 1u) != 0u)
            {
                attr.flags |= BUSTER_WF_DECL_STATIC;
            }
            if ((decl_flags & 2u) != 0u)
            {
                attr.flags |= BUSTER_WF_DECL_EXTERN;
            }
            if ((decl_flags & 4u) != 0u)
            {
                attr.flags |= BUSTER_WF_DECL_INLINE;
            }
            if (is_weak)
            {
                attr.flags |= BUSTER_WF_DECL_WEAK;
            }
            if (keep_fn)
            {
                attr.flags |= BUSTER_WF_DECL_USED;
            }
            const uint32_t aidx = wf_opt_note_decl(eng, name_id, &attr);
            const uint32_t attrs = name_id < opt->ident_meta_cap ? opt->ident_meta[name_id].attr_flags : attr.flags;
            // By this declaration or one before.
            s->always_inline = s->always_inline || (wf_decl_always_inline_bit(eng) | (eng->binds[name_id] & BUSTER_WF_FUNC_ALWAYS_INLINE_BIT)) != 0u;

            // Pack body tokens 64B-aligned with zero tail guard (#5304 layout).
            const uint32_t toff = (s->tok_kind_used + 63u) & ~63u;
            const uint32_t doff = (s->tok_data_used + 15u) & ~15u;
            const uint32_t holds = wf_opt_store_tokens(s, toff, doff, tile->kind + body_start, tile->data + body_start, tok_count);
            memset(s->tok_kind + toff + tok_count, 0, 4u);
            s->tok_kind_used = toff + tok_count + 4u;
            s->tok_longest = tok_count > s->tok_longest ? tok_count : s->tok_longest;
            memset(s->tok_data + doff + tok_count, 0, 16u);
            s->tok_data_used = doff + tok_count + 4u;
            const uint8_t body_pack = eng->pragma_pack;
            uint8_t fp_contract = opt->cur_fp_contract;
            uint8_t fenv_access = opt->cur_fenv_access;
            if (BUSTER_UNLIKELY((holds & BUSTER_WF_OPT_BODY_ATTRIBUTE) != 0u))
            {
                s->weak_in_body = s->weak_in_body || wf_opt_body_names_weak_cold(eng, s->tok_kind + toff, s->tok_data + doff, tok_count);
            }
            if (BUSTER_UNLIKELY((holds & BUSTER_WF_OPT_BODY_PRAGMA) != 0u))
            {
                wf_opt_capture_pragmas_cold(eng, s->tok_data + doff, body_start, tok_count, &fp_contract, &fenv_access);
            }

            // Capture compact RLE source-line spans overlapping [body_start .. body_end].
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

            const uint32_t poff = s->param_used;
            const uint32_t notes = wf_opt_store_params(eng, pids, ptys, nparams, extras);

            // Append the persistent function descriptor.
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
            // A previous declaration can also keep this definition. Its request
            // is on the frontend's keep list, in deferred emission order.
            if ((attr.flags & BUSTER_WF_DECL_USED) != 0u)
            {
                flags |= BUSTER_WF_OPT_FN_USED | BUSTER_WF_OPT_FN_KEEP;
            }
            if (is_deferred_inline)
            {
                flags |= BUSTER_WF_OPT_FN_DEFERRED_INLINE;
            }
            if (lazy_proto != 0u)
            {
                eng->lazy_protos[lazy_proto].definition = fn_idx + 1u;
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
                .param_notes = notes,
                .nparams = nparams,
                .wf_ret_ty = wf_ret_ty,
                .wf_fn_flags = wf_fn_flags,
                // Earlier declarations count too: `static int f(int) __attribute__((noinline));`.
                .attr_flags = attrs,
                .attr_idx = aidx,
                .name_mark = s->name_count,
                .fallback_ref_off = 0u,
                .fallback_ref_count = 0u,
                .flags = flags,
                .pragma_pack = body_pack,
                .fp_contract = fp_contract,
                .fenv_access = fenv_access,
                .kr_prototype = kr_definition && wf_fn_has_prototype_cold(eng, name_id),
                .lazy_proto = lazy_proto,
                .kr_promoted_mask = kr_promoted_mask,
            };

            opt->stats.captured_fns += 1u;
            if (is_deferred_inline)
            {
                opt->stats.captured_deferred_fns += 1u;
            }
            opt->stats.captured_body_toks += tok_count;
            opt->stats.captured_line_spans += ls_cnt;
            if (eng->tile_ident_count != s->name_seen[0])
            {
                s->name_floor = s->name_seen[1];
                s->name_seen[1] = s->name_seen[0];
                s->name_seen[0] = eng->tile_ident_count;
            }
            if (lazy_proto != 0u)
            {
                const WfLazyProto lp = eng->lazy_protos[lazy_proto];
                const uint32_t highest = wf_opt_highest_name(eng->lazy_tok_k + lp.tok_off, eng->lazy_tok_d + lp.tok_off, lp.tok_len);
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
static void wf_opt_lower_base_cold(WfEngine* eng, const WfOptFnDesc* fn)
{
    WfOptCtx* const opt = eng->opt;
    WfOptUnitStore* const s = &opt->store;
    WfTile* const tile = eng->tile;
    uint8_t* const own_kind = tile->kind;
    uint32_t* const own_data = tile->data;
    const uint32_t own_count = tile->count;
    wf_opt_require_params(eng, fn->fn_index);
    const uint32_t fn_flags = fn->wf_fn_flags;
    eng->cur_param_ids = s->param_ids + fn->param_off;
    eng->cur_param_types = s->param_wf_tys + fn->param_off;
    eng->fn_is_variadic = (fn->flags & BUSTER_WF_OPT_FN_VARIADIC) != 0u;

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
    eng->pragma_pack = fn->pragma_pack;
    eng->decl_is_weak = (fn->flags & BUSTER_WF_OPT_FN_WEAK) != 0u;
    opt->emitting_fallback = true;
    eng->cur_param_kr_promoted_mask = fn->kr_promoted_mask;
    wf_lower_function(eng, fn->name_id, fn->wf_ret_ty, fn_flags, 0u, fn->tok_count - 1u, true);
    eng->cur_param_kr_promoted_mask = (WfParamMask){ 0 };
    opt->emitting_fallback = false;
    if (eng->mop_count != 0u || eng->fn_fixup_count != 0u || eng->patch_count != 0u)
    {
        wf_flush_and_patch_tile(eng);
    }
    eng->pragma_pack = saved_pack;
    eng->fn_is_variadic = false;
    eng->decl_is_weak = false;
    tile->dyn_line_count = 0u;
    tile->kind = own_kind;
    tile->data = own_data;
    tile->count = own_count;
}

// Compiles FN with the optimizing path where it can, and else with -O0's lowering, or fails when that may not be used.
static void wf_opt_lower_captured_fallback_fn(WfEngine* eng, WfOptFnDesc* fn)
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
    optimized = compat && (fn->flags & BUSTER_WF_OPT_FN_OPT_ELIGIBLE) != 0u && wf_opt_codegen_try(&wf_opt_cg, eng, fn, &why);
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
        wf_opt_lower_base_cold(eng, fn);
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

// The parity switch changes the order of requests, without changing what the
// frontend resolves. In particular a pending list can contain names that
// require the declaring function's view. Leave that list for its usual reader.
BUSTER_WF_COLD
static void wf_opt_eager_decls_cold(WfEngine* eng)
{
    for (uint32_t id = 1u; id <= eng->ident_count && !eng->failed; id += 1u)
    {
        if (wf_bind_sym_kind(eng->binds[id]) != WF_SYM_FUNC || eng->fn_proto_idx[id] == 0u)
        {
            (void)wf_opt_ident_type(eng, id);
        }
    }
    for (uint32_t fi = 1u; fi <= eng->struct_field_count && !eng->failed; fi += 1u)
    {
        (void)wf_opt_field_type(eng, fi);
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
        if (BUSTER_UNLIKELY(opt->cfg.eager_decls))
        {
            wf_opt_eager_decls_cold(eng);
        }
#if BUSTER_WF_CHECK_LABELS
        wf_eh_optimized_count = 0u;
#endif
        s->name_sid = 0u;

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
                    waits = waits || (unreferenced && wf_opt_codegen_waits(&wf_opt_cg, eng, fn));
#endif
                    if (waits)
                    {
                        fn->flags |= BUSTER_WF_OPT_FN_DEFERRED_INLINE;
                    }
                    else
                    {
                        wf_opt_lower_captured_fallback_fn(eng, fn);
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
                    for (uint32_t fi = 0u; fi < s->fn_count; fi += 1u)
                    {
                        if (s->fns[fi].name_id == tid && (s->fns[fi].flags & BUSTER_WF_OPT_FN_DEFERRED_INLINE) != 0u &&
                            (((s->fns[fi].flags & BUSTER_WF_OPT_FN_C99_INLINE) == 0u) ||
                             wf_bind_fn_needs_extdef(eng->binds[tid])))
                        {
                            wf_name_deferred_fn_cold(eng, tid);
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
                        wf_opt_lower_captured_fallback_fn(eng, fn);
                    }
#if BUSTER_WF_OPT_CODEGEN
                    else if (rest && sid == 0u && wf_opt_codegen_is_left(&wf_opt_cg, fn))
                    {
                        progress = true;
                        (void)wf_opt_names_for(eng, fi);
                        wf_opt_codegen_check_left(&wf_opt_cg, eng, fn);
                    }
#endif
                }
            }
            eng->emitting_deferred = false;
            (void)wf_opt_names_for(eng, BUSTER_WF_OPT_NAMES_END);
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
            (uint64_t)s->param_used * 2u * sizeof(uint32_t) +
            (uint64_t)s->param_notes_used * sizeof(WfParamNote) +
            (uint64_t)s->line_span_used * sizeof(WfOptLineSpan) +
            (uint64_t)s->name_count * sizeof(WfOptNameLog) +
            (uint64_t)s->fallback_ref_used * sizeof(uint32_t) +
            (uint64_t)opt->type_count * sizeof(WfOptType) +
            (uint64_t)opt->fn_sig_count * sizeof(WfOptFnSig) +
            (uint64_t)opt->type_notes_used * sizeof(WfOptTypeNote) +
            (uint64_t)opt->attr_count * sizeof(WfDeclAttr);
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
