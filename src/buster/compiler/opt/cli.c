// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Optimizing CLI option parser for buster-opt and wf_opt_test (#5522 Opt-1.4).
#pragma once

typedef struct WfOptIsaFlag WfOptIsaFlag;
struct WfOptIsaFlag
{
    const char* name;
    uint64_t bit;
};

static const WfOptIsaFlag wf_opt_isa_flags[] = {
    { "sse3", BUSTER_WF_ISA_SSE3 },
    { "ssse3", BUSTER_WF_ISA_SSSE3 },
    { "sse4.1", BUSTER_WF_ISA_SSE4_1 },
    { "sse4.2", BUSTER_WF_ISA_SSE4_2 },
    { "popcnt", BUSTER_WF_ISA_POPCNT },
    { "cx16", BUSTER_WF_ISA_CX16 },
    { "crc32", BUSTER_WF_ISA_CRC32 },
    { "avx", BUSTER_WF_ISA_AVX },
    { "avx2", BUSTER_WF_ISA_AVX2 },
    { "bmi", BUSTER_WF_ISA_BMI },
    { "bmi2", BUSTER_WF_ISA_BMI2 },
    { "fma", BUSTER_WF_ISA_FMA },
    { "f16c", BUSTER_WF_ISA_F16C },
    { "lzcnt", BUSTER_WF_ISA_LZCNT },
    { "movbe", BUSTER_WF_ISA_MOVBE },
    { "avx512f", BUSTER_WF_ISA_AVX512F },
    { "avx512bw", BUSTER_WF_ISA_AVX512BW },
    { "avx512cd", BUSTER_WF_ISA_AVX512CD },
    { "avx512dq", BUSTER_WF_ISA_AVX512DQ },
    { "avx512vl", BUSTER_WF_ISA_AVX512VL },
    { "pclmul", BUSTER_WF_ISA_PCLMUL },
    { "vpclmulqdq", BUSTER_WF_ISA_VPCLMULQDQ },
    { "avx512vbmi", BUSTER_WF_ISA_AVX512VBMI },
    { "avx512vbmi2", BUSTER_WF_ISA_AVX512VBMI2 },
    { "avx512vnni", BUSTER_WF_ISA_AVX512VNNI },
    { "avx512bitalg", BUSTER_WF_ISA_AVX512BITALG },
    { "avx512vpopcntdq", BUSTER_WF_ISA_AVX512VPOPCNTDQ },
    { "avx512ifma", BUSTER_WF_ISA_AVX512IFMA },
    { "avx512bf16", BUSTER_WF_ISA_AVX512BF16 },
    { "gfni", BUSTER_WF_ISA_GFNI },
    { "aes", BUSTER_WF_ISA_AES },
    { "vaes", BUSTER_WF_ISA_VAES },
    { "adx", BUSTER_WF_ISA_ADX },
    { "sha", BUSTER_WF_ISA_SHA },
};

BUSTER_WF_COLD
static bool wf_opt_cli_parse_u32(const char* s, const char** end_out, uint32_t* val_out)
{
    bool ok = false;
    uint64_t v = 0u;
    const char* p = s;
    while (*p >= '0' && *p <= '9')
    {
        v = v * 10u + (uint64_t)(*p - '0');
        if (v > UINT32_MAX)
        {
            v = UINT32_MAX;
        }
        p += 1;
        ok = true;
    }
    if (end_out != NULL)
    {
        *end_out = p;
    }
    if (val_out != NULL)
    {
        *val_out = (uint32_t)v;
    }
    return ok;
}

BUSTER_WF_COLD
static bool wf_opt_cli_parse_bisect(WfCli* cli, WfOptCfg* cfg, const char* range_str, const char* opt_name)
{
    bool ok = false;
    uint32_t lo = 0u;
    uint32_t hi = 0u;
    const char* p = NULL;
    if (wf_opt_cli_parse_u32(range_str, &p, &lo))
    {
        if (*p == '\0')
        {
            hi = lo;
            ok = true;
        }
        else if (p[0] == '.' && p[1] == '.')
        {
            const char* p2 = NULL;
            if (wf_opt_cli_parse_u32(p + 2, &p2, &hi) && *p2 == '\0' && lo <= hi)
            {
                ok = true;
            }
        }
        else if (p[0] == '-')
        {
            const char* p2 = NULL;
            if (wf_opt_cli_parse_u32(p + 1, &p2, &hi) && *p2 == '\0' && lo <= hi)
            {
                ok = true;
            }
        }
    }
    if (ok)
    {
        cfg->bisect_active = true;
        cfg->bisect_lo = lo;
        cfg->bisect_hi = hi;
    }
    else
    {
        wf_cli_error(cli, "invalid --bisect-fn range (expected N or LO..HI), at", opt_name);
    }
    return ok;
}

// Consumes one optimizing-path CLI option if matched; returns true if handled (including on diagnostic).
BUSTER_WF_COLD
static bool wf_opt_cli_take(WfCli* cli, WfOptCfg* cfg, int argc, char** argv, int* io_i)
{
    bool handled = true;
    const char* const a = argv[*io_i];
    if (strcmp(a, "--wf-opt") == 0)
    {
        cfg->opt_active = true;
    }
    else if (strcmp(a, "--opt-strict") == 0)
    {
        cfg->opt_strict = true;
    }
    else if (strcmp(a, "--opt-report") == 0)
    {
        cfg->opt_report = true;
    }
    else if (strcmp(a, "--spmd-report") == 0)
    {
        cfg->spmd_report = true;
    }
    else if (wf_cli_starts_with(a, "--spmd-lanes="))
    {
        const char* end = NULL;
        uint32_t n = 0u;
        if (wf_opt_cli_parse_u32(a + 13, &end, &n) && *end == '\0' && wf_spmd_width(n))
        {
            cfg->spmd_lanes = (uint8_t)n;
        }
        else
        {
            wf_cli_error(cli, "expected 4, 8, 16, 32 or 64 in", a);
        }
    }
    else if (strcmp(a, "-fperiodic-loops") == 0 || strcmp(a, "-fno-periodic-loops") == 0)
    {
        cfg->periodic_loops = strcmp(a, "-fperiodic-loops") == 0;
    }
    else if (strcmp(a, "--opt-list") == 0)
    {
        cfg->opt_list = true;
    }
    else if (strcmp(a, "--opt-verify") == 0)
    {
        cfg->opt_verify = true;
    }
    else if (wf_cli_starts_with(a, "--opt-verify="))
    {
        cfg->opt_verify = true;
        cfg->record_path = a + 13;
        if (a[13] == '\0')
        {
            wf_cli_error(cli, "missing file name in", a);
        }
    }
    else if (strcmp(a, "--opt-capture-stats") == 0)
    {
        cfg->capture_stats = true;
    }
    else if (strcmp(a, "--opt-force-capture") == 0)
    {
        cfg->force_capture = true;
    }
    else if (wf_cli_starts_with(a, "--bisect-fn="))
    {
        (void)wf_opt_cli_parse_bisect(cli, cfg, a + 12, a);
    }
    else if (strcmp(a, "--bisect-fn") == 0)
    {
        if (*io_i + 1 < argc)
        {
            *io_i += 1;
            (void)wf_opt_cli_parse_bisect(cli, cfg, argv[*io_i], a);
        }
        else
        {
            wf_cli_error(cli, "missing argument to", a);
        }
    }
    else if (strcmp(a, "-O0") == 0)
    {
        cfg->opt_level = WF_OPT_O0;
    }
    else if (strcmp(a, "-O") == 0 || strcmp(a, "-O1") == 0)
    {
        cfg->opt_level = WF_OPT_O1;
    }
    else if (strcmp(a, "-O2") == 0)
    {
        cfg->opt_level = WF_OPT_O2;
    }
    else if (strcmp(a, "-O3") == 0)
    {
        cfg->opt_level = WF_OPT_O3;
    }
    else if (strcmp(a, "-Os") == 0)
    {
        cfg->opt_level = WF_OPT_OS;
    }
    else if (strcmp(a, "-Oz") == 0)
    {
        cfg->opt_level = WF_OPT_OZ;
    }
    else if (strcmp(a, "-Og") == 0)
    {
        cfg->opt_level = WF_OPT_OG;
    }
    else if (wf_cli_starts_with(a, "-march="))
    {
        const char* const v = a + 7;
        if (strcmp(v, "x86-64") == 0)
        {
            cfg->arch = WF_OPT_ARCH_X86_64;
        }
        else if (strcmp(v, "x86-64-v2") == 0)
        {
            cfg->arch = WF_OPT_ARCH_V2;
        }
        else if (strcmp(v, "x86-64-v3") == 0)
        {
            cfg->arch = WF_OPT_ARCH_V3;
        }
        else if (strcmp(v, "x86-64-v4") == 0)
        {
            cfg->arch = WF_OPT_ARCH_V4;
        }
        else if (strcmp(v, "znver5") == 0)
        {
            cfg->arch = WF_OPT_ARCH_ZNVER5;
        }
        else if (strcmp(v, "native") == 0)
        {
            cfg->arch = WF_OPT_ARCH_NATIVE;
        }
        else
        {
            wf_cli_error(cli, "unsupported -march target", a);
        }
    }
    else if (strcmp(a, "-ffp-contract=fast") == 0)
    {
        cfg->fp_contract = WF_OPT_FP_CONTRACT_FAST;
    }
    else if (strcmp(a, "-ffp-contract=on") == 0)
    {
        cfg->fp_contract = WF_OPT_FP_CONTRACT_ON;
    }
    else if (strcmp(a, "-ffp-contract=off") == 0)
    {
        cfg->fp_contract = WF_OPT_FP_CONTRACT_OFF;
    }
    else if (strcmp(a, "-ffast-math") == 0)
    {
        cfg->fast_math = true;
        cfg->no_math_errno = true;
    }
    else if (strcmp(a, "-fno-fast-math") == 0)
    {
        cfg->fast_math = false;
    }
    else if (strcmp(a, "-fno-math-errno") == 0)
    {
        cfg->no_math_errno = true;
    }
    else if (strcmp(a, "-fmath-errno") == 0)
    {
        cfg->no_math_errno = false;
    }
    else if (strcmp(a, "-fstrict-aliasing") == 0)
    {
        cfg->strict_aliasing = true;
        cfg->strict_aliasing_explicit = true;
    }
    else if (strcmp(a, "-fno-strict-aliasing") == 0)
    {
        cfg->strict_aliasing = false;
        cfg->strict_aliasing_explicit = true;
    }
    else if (strcmp(a, "-fwrapv") == 0)
    {
        cfg->wrapv = true;
    }
    else if (strcmp(a, "-fno-wrapv") == 0)
    {
        cfg->wrapv = false;
    }
    else if (strcmp(a, "-fno-optimize-sibling-calls") == 0 || strcmp(a, "-foptimize-sibling-calls") == 0)
    {
        cfg->no_sibling_calls = strcmp(a, "-fno-optimize-sibling-calls") == 0;
    }
    else if (strcmp(a, "-fno-inline") == 0 || strcmp(a, "-finline") == 0)
    {
        cfg->no_inline = strcmp(a, "-fno-inline") == 0;
    }
    else if (strcmp(a, "-fno-inline-functions") == 0 || strcmp(a, "-finline-functions") == 0)
    {
        cfg->inline_hinted = strcmp(a, "-fno-inline-functions") == 0;
    }
    else if (strcmp(a, "-fPIC") == 0 || strcmp(a, "-fpic") == 0)
    {
        cfg->pic = true;
        cfg->pie = false;
    }
    else if (strcmp(a, "-fno-PIC") == 0 || strcmp(a, "-fno-pic") == 0)
    {
        cfg->pic = false;
    }
    else if (strcmp(a, "-fPIE") == 0 || strcmp(a, "-fpie") == 0)
    {
        cfg->pie = true;
        cfg->pic = false;
    }
    else if (strcmp(a, "-fno-PIE") == 0 || strcmp(a, "-fno-pie") == 0)
    {
        cfg->pie = false;
    }
    else if (strcmp(a, "-g0") == 0)
    {
        cfg->debug_info = false;
    }
    else if (strcmp(a, "-g") == 0 || strcmp(a, "-g1") == 0 || strcmp(a, "-g2") == 0 || strcmp(a, "-g3") == 0 ||
             strcmp(a, "-ggdb") == 0 || wf_cli_starts_with(a, "-gdwarf"))
    {
        cfg->debug_info = true;
    }
    else if (a[0] == '-' && a[1] == 'm' && a[2] != '\0')
    {
        const bool disable = wf_cli_starts_with(a, "-mno-");
        const char* const fname = disable ? (a + 5) : (a + 2);
        bool matched = false;
        for (uint32_t fi = 0u; fi < (uint32_t)(sizeof(wf_opt_isa_flags) / sizeof(wf_opt_isa_flags[0])); fi += 1u)
        {
            if (strcmp(fname, wf_opt_isa_flags[fi].name) == 0)
            {
                if (disable)
                {
                    cfg->isa_off |= wf_opt_isa_flags[fi].bit;
                    cfg->isa_on &= ~wf_opt_isa_flags[fi].bit;
                }
                else
                {
                    cfg->isa_on |= wf_opt_isa_flags[fi].bit;
                    cfg->isa_off &= ~wf_opt_isa_flags[fi].bit;
                }
                matched = true;
                break;
            }
        }
        handled = matched;
    }
    else
    {
        handled = false;
    }
    return handled;
}
