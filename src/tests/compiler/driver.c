// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Lean standalone Wavefront Engine driver, Milestone 0/1 benchmark harness & Clang oracle test suite.
#define _GNU_SOURCE
#include <buster/compiler/unit.c>
#include <buster/compiler/cli.c>
#include "mops.c"
#include <stdarg.h>
#include <buster/cpu.h>
#include <limits.h>
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static WfEngine eng;
static WfCli wf_driver_cli;
static WfCensus g_census;
static WfRecorder g_rec;
static WfPerfStages g_perf_stages;

static void wf_print_stage_report(const char* label, uint64_t src_bytes, const WfTimings* st, uint64_t total_ns, uint32_t rep_count)
{
    // A zero repetition count from the command line reports one pass rather than dividing by zero.
    const uint32_t reps = rep_count != 0u ? rep_count : 1u;
    const double s_tot = (double)total_ns / (double)reps / 1e9;
    const double gbps = ((double)src_bytes / 1e9) / (s_tot > 0.0 ? s_tot : 1e-12);
    const double t0_pct = st->total_idents != 0u ? (100.0 * (double)st->t0_hits / (double)st->total_idents) : 0.0;
    const double l1_pct = st->total_idents != 0u ? (100.0 * (double)(st->t0_hits + st->l1_hits) / (double)st->total_idents) : 0.0;
    printf("%s: %.3f ms/iter (%.2f GB/s) | src=%.2f MB toks=%llu idents=%llu (T0=%.1f%% L1D=%.1f%%) funcs=%llu mops=%llu .text=%llu B\n",
           label,
           s_tot * 1e3,
           gbps,
           (double)src_bytes / 1e6,
           (unsigned long long)(st->total_tokens / reps),
           (unsigned long long)(st->total_idents / reps),
           t0_pct,
           l1_pct,
           (unsigned long long)(st->total_funcs / reps),
           (unsigned long long)(st->total_mops / reps),
           (unsigned long long)(st->total_text_bytes / reps));
    printf("  breakdown (ms): read=%.3f lex=%.3f intern=%.3f pp=%.3f struct=%.3f lower+enc=%.3f elf+write=%.3f\n",
           (double)st->io_read_ns / (double)reps / 1e6,
           (double)st->lex_ns / (double)reps / 1e6,
           (double)st->intern_ns / (double)reps / 1e6,
           (double)st->pp_ns / (double)reps / 1e6,
           (double)st->struct_ns / (double)reps / 1e6,
           (double)st->lower_ns / (double)reps / 1e6,
           (double)st->elf_write_ns / (double)reps / 1e6);
}

// Generate a realistic 9.51 MB C benchmark (matching sqlite3.c's exact byte size, ~35% comments,
// structs, pointers, loops, conditionals, calls, arrays, macros, and static tables) with a
// callable checksum function verified against `clang -O2`.
static int wf_generate_corpus(const char* out_path, uint64_t target_bytes)
{
    int result;
    FILE* const f = fopen(out_path, "wb");
    if (f == NULL)
    {
        perror("fopen");
        result = 1;
    }
    else
    {
        fputs("/* Wavefront realistic C benchmark corpus (modeled on sqlite3.c density) */\n"
              "#define WF_MASK_LO 0x3ff\n"
              "#define WF_SEED_K 2654435761\n"
              "#if 0\n"
              "/* Inactive debug block skipped by Stage 1 #if-0 warp */\n"
              "int wf_never_compiled(int x) { return x * x + 99999; }\n"
              "#endif\n"
              "typedef unsigned int u32;\n"
              "typedef long i64;\n"
              "typedef unsigned long u64;\n"
              "struct WfPage {\n"
              "    int id;\n"
              "    int flags;\n"
              "    int count;\n"
              "    int limit;\n"
              "    int* cells;\n"
              "    struct WfPage* next;\n"
              "};\n"
              "typedef struct WfPage WfPage;\n"
              "static int wf_lut[16] = { 3, 7, 11, 17, 23, 29, 31, 37, 41, 43, 47, 53, 59, 61, 67, 71 };\n"
              "int wf_leaf_mix(int a, int b, int c) {\n"
              "    int x = (a ^ b) + (c << 2) - (a & WF_MASK_LO);\n"
              "    if (x < 0) { x = -x + 7; } else { x = x ^ (b >> 1); }\n"
              "    return x + wf_lut[x & 15];\n"
              "}\n\n",
              f);

        uint32_t fn = 0u;
        while ((uint64_t)ftell(f) + 4096u < target_bytes)
        {
            // ~35% realistic block comments matching sqlite3.c's 3.47 MB / 9.51 MB comment fraction.
            fprintf(f,
                    "/*\n"
                    "** B-tree page evaluation helper #%u: scans cell offsets, updates accumulator\n"
                    "** state across linked pages, validates flag bits against mask thresholds,\n"
                    "** and combines shifted keys with deterministic wraparound arithmetic.\n"
                    "** Preserves exact SysV x86-64 ABI semantics across calls and pointers.\n"
                    "**\n"
                    "** Preconditions: pg != 0, pg->cells != 0, n >= 0, n <= pg->limit.\n"
                    "** Postconditions: returns deterministic 32-bit mixed checksum of visited\n"
                    "** entries and updates pg->flags with folded parity bits for verification.\n"
                    "*/\n",
                    fn);

            // Varied function body (~220-300 tokens, structs, arrays, loops, branches, arithmetic, calls).
            const uint32_t k0 = (fn * 7u + 3u) & 31u;
            const uint32_t k1 = (fn * 13u + 5u) & 63u;
            const uint32_t k2 = (fn * 17u + 1u) & 15u;
            fprintf(f,
                    "static int wf_table_%u[8] = { %u, %u, %u, %u, %u, %u, %u, %u };\n"
                    "int wf_fn_%u(WfPage* pg, int n, int seed) {\n"
                    "    int acc = seed + pg->id * %u - pg->flags;\n"
                    "    int lim = pg->count;\n"
                    "    int i = 0;\n"
                    "    int step = %u;\n"
                    "    if (n < lim) { lim = n; }\n"
                    "    while (i < lim) {\n"
                    "        int v = pg->cells[i];\n"
                    "        int t = ((v + acc) ^ (i * %u + %u)) + wf_table_%u[i & 7];\n"
                    "        if ((t & 3) == 0) {\n"
                    "            acc = acc + (t >> 1) - (v & WF_MASK_LO);\n"
                    "        } else if ((t & 3) == 1) {\n"
                    "            acc = (acc ^ t) + ((v << 2) - i);\n"
                    "        } else {\n"
                    "            acc = acc - (t & 255) + (v + step);\n"
                    "        }\n"
                    "        if (acc > 1000000) { acc -= 500000; }\n"
                    "        i += 1;\n"
                    "    }\n"
                    "    for (int j = 0; j < 4; j += 1) {\n"
                    "        int m = wf_lut[(j + %u) & 15];\n"
                    "        acc = (acc + m) ^ ((acc >> 3) + j * %u);\n"
                    "    }\n"
                    "    int extra = wf_leaf_mix(acc, lim, pg->limit + %u);\n"
                    "    pg->flags = (pg->flags ^ extra) & 0x7fffffff;\n"
                    "    return acc + extra;\n"
                    "}\n\n",
                    fn,
                    (fn + 1u) & 255u, (fn + 5u) & 255u, (fn + 9u) & 255u, (fn + 13u) & 255u,
                    (fn + 17u) & 255u, (fn + 21u) & 255u, (fn + 25u) & 255u, (fn + 29u) & 255u,
                    fn,
                    k0 + 1u,
                    k2 + 1u,
                    k2 + 3u, k1 + 1u, fn,
                    k2,
                    k0 + 5u,
                    k1);
            fn += 1u;
        }

        // Emit top-level verifier entrypoint calling first 16 + last 4 functions!
        fputs("int wf_corpus_verify(void) {\n"
              "    int buf[16];\n"
              "    for (int i = 0; i < 16; i += 1) { buf[i] = i * 37 + 19; }\n"
              "    WfPage pg;\n"
              "    pg.id = 42;\n"
              "    pg.flags = 7;\n"
              "    pg.count = 16;\n"
              "    pg.limit = 16;\n"
              "    pg.cells = buf;\n"
              "    pg.next = &pg;\n"
              "    int sum = 0;\n",
              f);
        for (uint32_t i = 0u; i < 16u && i < fn; i += 1u)
        {
            fprintf(f, "    sum = sum ^ wf_fn_%u(&pg, 16, sum + %u);\n", i, i + 1u);
        }
        if (fn > 20u)
        {
            for (uint32_t i = fn - 4u; i < fn; i += 1u)
            {
                fprintf(f, "    sum = sum + wf_fn_%u(&pg, 12, sum);\n", i);
            }
        }
        fputs("    return sum + pg.flags;\n}\n", f);
        const long final_sz = ftell(f);
        fclose(f);
        printf("generated %s: %ld bytes (%.2f MB), %u functions\n", out_path, final_sz, (double)final_sz / 1e6, fn + 2u);
        result = 0;
    }
    return result;
}

// A label in the pool that grows down has a zero before it, and both are above the pool that grows up, also where that is the last room there is
// (#6555). What an earlier unit left below a label must not make it a library builtin's.
static bool wf_test_pool_label(void)
{
    static const uint8_t label[] = "strlen";
    static const uint8_t builtin[] = "__builtin_strlen";
    static uint8_t pool[256];
    const uint32_t cap = 64u;
    const uint32_t len = (uint32_t)sizeof(label) - 1u;
    WfEngine* const e = calloc(1u, sizeof(WfEngine));
    bool ok = e != NULL;
    if (ok)
    {
        e->str_pool = pool;
        e->str_pool_cap = cap;
        e->pipe_active = true;

        // One byte too few: nothing is written and the unit fails.
        memset(pool, 'x', sizeof(pool));
        e->asm_str_top = cap + len + 1u;
        ok = wf_pool_label_cold(e, label, len) == 0u && e->failed && e->asm_str_top == cap + len + 1u;
        for (uint32_t i = 0u; i < sizeof(pool); i += 1u)
        {
            ok = ok && pool[i] == 'x';
        }

        // Exactly enough: the zero is the first byte above the other pool.
        e->failed = false;
        e->asm_str_top = cap + len + 2u;
        ok = ok && wf_pool_label_cold(e, label, len) == cap + 1u && !e->failed && pool[cap - 1u] == 'x' && pool[cap] == 0u &&
             memcmp(pool + cap + 1u, label, len + 1u) == 0 && pool[cap + len + 2u] == 'x';

        // A builtin's name, the pool given back for the next unit, and a label whose place is the end of that name.
        const uint32_t top = 200u;
        e->asm_str_top = top;
        const uint32_t first = wf_pool_label_cold(e, builtin, (uint32_t)sizeof(builtin) - 1u);
        const WfObjSym from_builtin = { .name_off = first + 10u, .shndx = SHN_UNDEF };
        ok = ok && first != 0u && wf_sym_is_builtin_use_cold(e, &from_builtin);
        e->asm_str_top = top;
        const uint32_t second = wf_pool_label_cold(e, label, len);
        const WfObjSym from_label = { .name_off = second, .shndx = SHN_UNDEF };
        ok = ok && second == first + 10u && !wf_sym_is_builtin_use_cold(e, &from_label);

        // The next one ends where the zero is.
        const uint32_t third = wf_pool_label_cold(e, builtin, (uint32_t)sizeof(builtin) - 1u);
        const WfObjSym beside = { .name_off = third + 10u, .shndx = SHN_UNDEF };
        ok = ok && third + (uint32_t)sizeof(builtin) == second && wf_sym_is_builtin_use_cold(e, &beside) && !wf_sym_is_builtin_use_cold(e, &from_label);
        free(e);
    }
    if (!ok)
    {
        fprintf(stderr, "FAIL: a label in the pool that grows down\n");
    }
    return ok;
}

// The index folds four bytes together. Check the two masks against the scalar grammar for every byte in every lane.
static bool wf_test_name_masks(void)
{
    bool ok = true;
    const __m512i lanes = _mm512_load_si512(wf_iota64);
    for (uint32_t base = 0u; base < 256u && ok; base += 1u)
    {
        const __m512i v = _mm512_add_epi8(lanes, _mm512_set1_epi8((char)base));
        const uint64_t word = wf_name_mask(v);
        const uint64_t start = wf_name_start_mask(v);
        for (uint32_t lane = 0u; lane < 64u; lane += 1u)
        {
            const uint8_t c = (uint8_t)(base + lane);
            if (((word >> lane) & 1u) != wf_pp_is_ident_cont(c) || ((start >> lane) & 1u) != wf_pp_is_ident_start(c))
            {
                printf("wf_test_name_masks: byte %u in lane %u\n", (unsigned)c, lane);
                ok = false;
                break;
            }
        }
    }
    return ok;
}

// Verify that the #line cache keeps its logical line wide and unclamped, so forward saturation followed by a
// backward lookup gives the same answer as a fresh lookup, and that saved include-point state restores the wide
// anchor (#5527).
static bool wf_test_line_cache_order(void)
{
    bool ok = false;
    if (wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
    {
        const char* const nl_src = "\n\n\n\n\n\n\n\n";
        const uint32_t n = (uint32_t)strlen(nl_src);
        memcpy(eng.src_arena, nl_src, n);
        memset(eng.src_arena + n, 0, BUSTER_WF_SRC_PAD);
        eng.src = eng.src_arena;
        eng.src_len = n;
        eng.src_mapped_len = 0u;
        eng.src_arena_used = (uint32_t)((((uint64_t)n + 4095u) & ~UINT64_C(4095)) + 4096u);
        wf_init_src_frame_0(&eng, "<line_cache_order>", n);
        WfIncFrame* const fr = &eng.inc_stack[eng.inc_depth];
        // Forward over four newlines from INT32_MAX-1 saturates the returned line but keeps the exact logical line.
        fr->line_off = 0u;
        fr->line_num = (int64_t)INT32_MAX - 1;
        const int32_t fwd = wf_pp_line_at_off_cold(&eng, 4u);
        const int32_t back = wf_pp_line_at_off_cold(&eng, 1u);
        const int32_t fwd_again = wf_pp_line_at_off_cold(&eng, 4u);
        // The compositional replay's saved include point must carry that wide line across a fallback restore.
        WfHdrIncPoint saved;
        memset(&saved, 0, sizeof(saved));
        saved.line_off = fr->line_off;
        saved.line_num = fr->line_num;
        fr->line_off = 0u;
        fr->line_num = 1;
        fr->line_off = saved.line_off;
        fr->line_num = saved.line_num;
        const int32_t restored = wf_pp_line_at_off_cold(&eng, 1u);
        if (fwd == INT32_MAX && back == INT32_MAX && fwd_again == INT32_MAX && restored == INT32_MAX)
        {
            printf("wf_test_line_cache_order: fwd=%d back=%d fwd_again=%d restored=%d\n", fwd, back, fwd_again, restored);
            ok = true;
        }
        else
        {
            fprintf(stderr, "FAIL: #line cache order dependence: fwd=%d back=%d fwd_again=%d restored=%d\n",
                    fwd, back, fwd_again, restored);
        }
        wf_engine_destroy(&eng);
    }
    return ok;
}

// The host's version of the engine (#5672, cpu.h). The selection, over CPUID and XCR0 values frozen from two
// machines: each feature a version needs is cleared in turn, which must take the version away, as must the OS state it
// needs. Then this CPU's own values, against the compiler runtime's CPU model, which reads the OS's state too.
static bool wf_test_host_tier(void)
{
    static const struct
    {
        const char* name;
        HostCpu cpu;
    } machines[2] = {
        // host_cpu_read on benchpress (Ryzen 7 9700X, Linux 6.18.50), 2026-12-21.
        {
            .name = "Ryzen 7 9700X",
            .cpu = {
                .leaf1_ecx = 0x7ed8320bu,
                .leaf7_ebx = 0xf1bf97abu,
                .leaf7_ecx = 0x19405fdeu,
                .extended1_ecx = 0x75c237ffu,
                .xcr0 = 0x2e7u,
            },
        },
        // host_cpu_read in a cloud session's container (Intel Xeon, family 6 model 167, under a hypervisor), 2026-12-21.
        {
            .name = "Intel Xeon (cloud)",
            .cpu = {
                .leaf1_ecx = 0xfffa3203u,
                .leaf7_ebx = 0xf1bf2ffbu,
                .leaf7_ecx = 0x1b415f5eu,
                .extended1_ecx = 0x00000121u,
                .xcr0 = 0x602e7u,
            },
        },
    };
    // x86-64-v3 and AES-NI. Leaf 1 ECX: SSE3 (bit 0), SSSE3 (9), FMA (12), CMPXCHG16B (13), SSE4.1 (19), SSE4.2 (20),
    // MOVBE (22), POPCNT (23), AES (25), XSAVE (26), OSXSAVE (27), AVX (28), F16C (29). Leaf 7 EBX: BMI1 (3), AVX2 (5),
    // BMI2 (8). Leaf 0x80000001 ECX: LAHF (0), LZCNT (5).
    const uint32_t needs_v3_leaf1 = 0x3ed83201u;
    const uint32_t needs_v3_leaf7_ebx = 0x00000128u;
    const uint32_t needs_v3_extended1 = 0x00000021u;
    // The Zen 5 version beyond them. Leaf 7 EBX: AVX-512 F (16), DQ (17), CD (28), BW (30), VL (31). Leaf 7 ECX: VBMI
    // (1), VBMI2 (6), GFNI (8), VAES (9), VNNI (11), BITALG (12), VPOPCNTDQ (14).
    const uint32_t needs_zen5_leaf7_ebx = 0xd0030000u;
    const uint32_t needs_zen5_leaf7_ecx = 0x00005b42u;
    uint32_t failures = 0u;
    uint32_t checks = 0u;
    for (uint32_t m = 0u; m < 2u; m += 1u)
    {
        const HostCpu real = machines[m].cpu;
        checks += 1u;
        if (host_tier_select(&real) != HOST_TIER_ZEN5)
        {
            fprintf(stderr, "FAIL: wf_test_host_tier %s: not the Zen 5 version\n", machines[m].name);
            failures += 1u;
        }
        for (uint32_t bit = 0u; bit < 32u; bit += 1u)
        {
            const uint32_t mask = UINT32_C(1) << bit;
            // [0] leaf 1, [1] leaf 7 EBX, [2] leaf 7 ECX, [3] leaf 0x80000001: the version left once the bit is cleared,
            // from the bits each version needs, written here apart from cpu.h's.
            const HostTier without[4] = {
                (needs_v3_leaf1 & mask) != 0u ? HOST_TIER_NONE : HOST_TIER_ZEN5,
                (needs_v3_leaf7_ebx & mask) != 0u ? HOST_TIER_NONE : (needs_zen5_leaf7_ebx & mask) != 0u ? HOST_TIER_V3 : HOST_TIER_ZEN5,
                (needs_zen5_leaf7_ecx & mask) != 0u ? HOST_TIER_V3 : HOST_TIER_ZEN5,
                (needs_v3_extended1 & mask) != 0u ? HOST_TIER_NONE : HOST_TIER_ZEN5,
            };
            for (uint32_t field = 0u; field < 4u; field += 1u)
            {
                HostCpu cpu = real;
                uint32_t* const words[4] = { &cpu.leaf1_ecx, &cpu.leaf7_ebx, &cpu.leaf7_ecx, &cpu.extended1_ecx };
                *words[field] &= ~mask;
                checks += 1u;
                if (host_tier_select(&cpu) != without[field])
                {
                    fprintf(stderr, "FAIL: wf_test_host_tier %s: field %u without bit %u selects %d, not %d\n", machines[m].name, field, bit, (int)host_tier_select(&cpu),
                            (int)without[field]);
                    failures += 1u;
                }
            }
        }
        // XCR0: without the opmask, the ZMM upper halves or ZMM16 to ZMM31 (bits 5, 6, 7) a hypervisor or OS has hidden
        // AVX-512 and the x86-64-v3 version runs; without AVX's or SSE's state (bits 2, 1) nothing does.
        for (uint32_t bit = 1u; bit < 8u; bit += 1u)
        {
            HostCpu cpu = real;
            cpu.xcr0 &= ~(UINT64_C(1) << bit);
            const HostTier expected = bit == 1u || bit == 2u ? HOST_TIER_NONE : bit >= 5u ? HOST_TIER_V3 : HOST_TIER_ZEN5;
            checks += 1u;
            if (host_tier_select(&cpu) != expected)
            {
                fprintf(stderr, "FAIL: wf_test_host_tier %s: XCR0 without bit %u selects %d, not %d\n", machines[m].name, bit, (int)host_tier_select(&cpu), (int)expected);
                failures += 1u;
            }
        }
    }
    // A CPU with no AVX-512 at all and XCR0 = 7, as Zen 3 and Intel's client CPUs since Alder Lake report; one with
    // nothing; one with everything.
    HostCpu plain = machines[0].cpu;
    plain.leaf7_ebx &= ~needs_zen5_leaf7_ebx;
    plain.leaf7_ecx &= ~needs_zen5_leaf7_ecx;
    plain.xcr0 = 0x7u;
    const HostCpu nothing = { 0 };
    const HostCpu everything = {
        .leaf1_ecx = UINT32_MAX,
        .leaf7_ebx = UINT32_MAX,
        .leaf7_ecx = UINT32_MAX,
        .extended1_ecx = UINT32_MAX,
        .xcr0 = UINT64_MAX,
    };
    checks += 3u;
    if (host_tier_select(&plain) != HOST_TIER_V3 || host_tier_select(&nothing) != HOST_TIER_NONE || host_tier_select(&everything) != HOST_TIER_ZEN5)
    {
        fprintf(stderr, "FAIL: wf_test_host_tier: a CPU without AVX-512, with nothing or with everything selects %d, %d, %d\n", (int)host_tier_select(&plain),
                (int)host_tier_select(&nothing), (int)host_tier_select(&everything));
        failures += 1u;
    }
    const HostCpu here = host_cpu_read();
    const bool oracle_v3 = __builtin_cpu_supports("x86-64-v3") != 0 && __builtin_cpu_supports("aes") != 0;
    const bool oracle_zen5 = oracle_v3 && __builtin_cpu_supports("x86-64-v4") != 0 && __builtin_cpu_supports("avx512vbmi") != 0 && __builtin_cpu_supports("avx512vbmi2") != 0 &&
                             __builtin_cpu_supports("avx512vpopcntdq") != 0 && __builtin_cpu_supports("avx512bitalg") != 0 && __builtin_cpu_supports("avx512vnni") != 0 &&
                             __builtin_cpu_supports("gfni") != 0 && __builtin_cpu_supports("vaes") != 0;
    const HostTier oracle = oracle_zen5 ? HOST_TIER_ZEN5 : oracle_v3 ? HOST_TIER_V3 : HOST_TIER_NONE;
    checks += 1u;
    if (host_tier_select(&here) != oracle)
    {
        fprintf(stderr, "FAIL: wf_test_host_tier: this CPU selects %d, the compiler runtime's CPU model %d (leaf 1 %08x, leaf 7 %08x %08x, extended %08x, XCR0 %llx)\n",
                (int)host_tier_select(&here), (int)oracle, here.leaf1_ecx, here.leaf7_ebx, here.leaf7_ecx, here.extended1_ecx, (unsigned long long)here.xcr0);
        failures += 1u;
    }
    if (failures == 0u)
    {
        printf("wf_test_host_tier: PASS (%u checks; this CPU: version %d)\n", checks, (int)host_tier_select(&here));
    }
    return failures == 0u;
}

// Verify unity T1M heap growth (wf_t1_grow_cold): exceed initial t1_grow_limit with distinct 15 B identifiers (#5371).
static bool wf_test_unity_t1m_grow(void)
{
    bool ok = false;
    if (wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_UNITY))
    {
        const uint32_t init_shift = eng.t1_shift;
        const uint32_t init_limit = eng.t1_grow_limit;
        const uint32_t n_idents = init_limit + 2048u;
        if (init_shift == BUSTER_WF_T1_UNITY_SHIFT && !eng.t1_heap && n_idents + 256u < BUSTER_WF_MAX_IDENTS)
        {
            char* const dst = (char*)eng.src_arena;
            uint64_t pos = 0u;
            const uint64_t cap = BUSTER_WF_SRC_ARENA_BYTES - 4096u;
            bool buf_ok = true;
            for (uint32_t i = 0u; i < n_idents; i += 1u)
            {
                if (pos + 64u >= cap)
                {
                    buf_ok = false;
                    break;
                }
                const int n = (i < 16u || i + 16u >= n_idents)
                                  ? snprintf(dst + pos, 64u, "static int med_ident_%05u = %u;\n", i, i)
                                  : snprintf(dst + pos, 64u, "typedef int med_ident_%05u;\n", i);
                if (n <= 0)
                {
                    buf_ok = false;
                    break;
                }
                pos += (uint64_t)n;
            }
            if (buf_ok && pos + 256u < cap)
            {
                const int tail = snprintf(
                    dst + pos,
                    256u,
                    "int t1m_grow_fn(void) { return med_ident_00000 + med_ident_00001 + med_ident_%05u + med_ident_%05u; }\n",
                    n_idents - 2u,
                    n_idents - 1u);
                if (tail > 0)
                {
                    pos += (uint64_t)tail;
                    memset(eng.src_arena + pos, 0, BUSTER_WF_SRC_PAD);
                    eng.src = eng.src_arena;
                    eng.src_len = pos;
                    eng.src_mapped_len = 0u;
                    eng.src_arena_used = (uint32_t)(((pos + 4095u) & ~UINT64_C(4095)) + 4096u);
                    wf_init_src_frame_0(&eng, "<t1m_grow>", pos);
                    if (wf_compile_memory(&eng, false) &&
                        eng.t1_heap &&
                        eng.t1_shift == init_shift + 1u &&
                        eng.t1_used > init_limit &&
                        eng.elf_out_size > 0u)
                    {
                        printf("wf_test_unity_t1m_grow: t1_heap=%u t1_shift=%u->%u t1_used=%u limit=%u\n",
                               (unsigned)eng.t1_heap,
                               init_shift,
                               eng.t1_shift,
                               eng.t1_used,
                               init_limit);
                        ok = true;
                    }
                    else
                    {
                        fprintf(stderr,
                                "FAIL: unity T1M grow invariant (ok_reason=%s t1_heap=%u t1_shift=%u->%u t1_used=%u limit=%u elf=%u)\n",
                                eng.fail_reason != NULL ? eng.fail_reason : "none",
                                (unsigned)eng.t1_heap,
                                init_shift,
                                eng.t1_shift,
                                eng.t1_used,
                                init_limit,
                                eng.elf_out_size);
                    }
                }
            }
        }
        else
        {
            fprintf(stderr, "FAIL: unexpected unity T1M initial state (t1_shift=%u t1_heap=%u limit=%u)\n",
                    init_shift, (unsigned)eng.t1_heap, init_limit);
        }
        wf_engine_destroy(&eng);
    }
    return ok;
}

// Appends one formatted piece to an in-memory test source, rejecting overflow.
static bool wf_test_medium_emit(char* dst, uint64_t cap, uint64_t* pos, const char* fmt, ...)
{
    bool ok = false;
    if (*pos < cap)
    {
        va_list ap;
        va_start(ap, fmt);
        const int n = vsnprintf(dst + *pos, (size_t)(cap - *pos), fmt, ap);
        va_end(ap);
        if (n > 0 && (uint64_t)n < cap - *pos)
        {
            *pos += (uint64_t)n;
            ok = true;
        }
    }
    return ok;
}

// MEDIUM_UNIT compact tables start in the shared vfs_slab THP; this forces every compact table past its initial cap
// so each wf_grow_*_cold path runs (under wf_gates' ASan+UBSan sweep too) and still compiles to an object (#5349).
static bool wf_test_medium_compact_growth(void)
{
    bool ok = false;
    if (wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_MEDIUM_UNIT))
    {
        const bool init_ok = eng.ident_cap == 4096u && eng.macro_cap == 2048u && eng.reloc_cap == 1024u &&
                             eng.patch_cap == 1024u && eng.sym_cap == 512u && eng.fn_sig_cap == 256u &&
                             eng.lazy_proto_cap == 512u && eng.struct_cap == 256u && eng.struct_field_cap == 512u &&
                             eng.pp_tok_cap == 4096u && eng.lazy_tok_cap == 4096u && eng.str_pool_cap == 32768u &&
                             eng.l2_mask == 511u && eng.memb_mask == 1023u && eng.label_off_cap == 4096u &&
                             eng.t1l_mask == 511u && eng.vfs_floor > 0u && eng.vfs_floor <= BUSTER_WF_HUGE_PAGE;
        char* const dst = (char*)eng.src_arena;
        const uint64_t cap = BUSTER_WF_VFS_ARENA_BASE - 8192u;
        uint64_t pos = 0u;
        bool gen_ok = init_ok;
        // 300 structs with 3 fields each: struct_cap 256 and struct_field_cap 512.
        for (uint32_t i = 0u; gen_ok && i < 300u; i += 1u)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos,
                                         "struct S%u { int a%u; int b%u; int c%u; }; struct S%u sv%u;\n",
                                         i, i, i, i, i, i);
        }
        // 2200 function-like macros, expanded later: macro_cap 2048 and pp_tok_cap 4096 (plus >4096 identifiers).
        for (uint32_t i = 0u; gen_ok && i < 2200u; i += 1u)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos, "#define FM%u(P%u) (P%u + %u + 1 + 2 + 3)\n",
                                         i, i, i, i);
        }
        // 36 long asm labels append >32 KiB to str_pool: str_pool_cap 32768.
        char label[1024];
        for (uint32_t i = 0u; gen_ok && i < 36u; i += 1u)
        {
            const int n = snprintf(label, sizeof(label), "asm_%u_", i);
            if (n <= 0 || (uint32_t)n + 901u > sizeof(label))
            {
                gen_ok = false;
                break;
            }
            memset(label + n, 'a', 900u);
            label[n + 900] = '\0';
            gen_ok = wf_test_medium_emit(dst, cap, &pos, "int ar%u(int) __asm__(\"%s\");\n", i, label);
        }
        // 600 ten-parameter prototypes: lazy_proto_cap 512 and lazy_tok_cap 4096.
        const char* const params = "int p0, int p1, int p2, int p3, int p4, int p5, int p6, int p7, int p8, int p9";
        for (uint32_t i = 0u; gen_ok && i < 600u; i += 1u)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos, "int proto%u(%s);\n", i, params);
        }
        // 600 double functions with 2 branches each: fn_sig_cap 256 and >1024 branch patches in one tile.
        for (uint32_t i = 0u; gen_ok && i < 600u; i += 1u)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos,
                                         "double pf%u(double x) { if (x > %u.0) { x += 1.0; } if (x < 0.0) { x -= 1.0; } return x; }\n",
                                         i, i);
        }
        // 1300 globals and uses: sym_cap 512 and reloc_cap 1024.
        for (uint32_t i = 0u; gen_ok && i < 1300u; i += 1u)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos, "int gv%u = %u;\n", i, i);
        }
        if (gen_ok)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos, "int use_globals(void) { return ");
        }
        for (uint32_t i = 0u; gen_ok && i < 1300u; i += 1u)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos, "%s gv%u", i == 0u ? "" : "+", i);
        }
        if (gen_ok)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos, "; }\nint use_funcs(void) { return ");
        }
        for (uint32_t i = 0u; gen_ok && i < 600u; i += 1u)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos, "%s(int)pf%u(1.0)", i == 0u ? "" : "+", i);
        }
        if (gen_ok)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos, "; }\nint use_macros(void) { return ");
        }
        for (uint32_t i = 0u; gen_ok && i < 2200u; i += 1u)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos, "%sFM%u(1)", i == 0u ? "" : "+", i);
        }
        if (gen_ok)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos, "; }\nint branches(int x) {\n");
        }
        for (uint32_t i = 0u; gen_ok && i < 1100u; i += 1u)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos, "if (x == %u) { x += 1; }\n", i);
        }
        if (gen_ok)
        {
            gen_ok = wf_test_medium_emit(dst, cap, &pos, "return x; }\n");
        }
        if (gen_ok)
        {
            memset(eng.src_arena + pos, 0, BUSTER_WF_SRC_PAD);
            eng.src = eng.src_arena;
            eng.src_len = pos;
            eng.src_mapped_len = 0u;
            eng.src_arena_used = (uint32_t)(((pos + 4095u) & ~UINT64_C(4095)) + 4096u);
            wf_init_src_frame_0(&eng, "<medium_grow>", pos);
            const bool compiled = wf_compile_memory(&eng, false);
            const bool grew = eng.ident_cap > 4096u && eng.macro_cap > 2048u && eng.reloc_cap > 1024u &&
                              eng.patch_cap > 1024u && eng.sym_cap > 512u && eng.fn_sig_cap > 256u &&
                              eng.lazy_proto_cap > 512u && eng.struct_cap > 256u && eng.struct_field_cap > 512u &&
                              eng.pp_tok_cap > 4096u && eng.lazy_tok_cap > 4096u && eng.str_pool_cap > 32768u;
            if (compiled && grew && eng.elf_out_size > 0u)
            {
                printf("wf_test_medium_compact_growth: ident=%u macro=%u reloc=%u patch=%u sym=%u fn_sig=%u lazy_proto=%u struct=%u field=%u pp_tok=%u lazy_tok=%u str_pool=%u\n",
                       eng.ident_cap, eng.macro_cap, eng.reloc_cap, eng.patch_cap, eng.sym_cap, eng.fn_sig_cap,
                       eng.lazy_proto_cap, eng.struct_cap, eng.struct_field_cap, eng.pp_tok_cap, eng.lazy_tok_cap,
                       eng.str_pool_cap);
                ok = true;
            }
            else
            {
                fprintf(stderr,
                        "FAIL: medium compact growth compile=%d grew=%d elf=%u reason=%s caps ident=%u macro=%u reloc=%u patch=%u sym=%u fn_sig=%u lazy_proto=%u struct=%u field=%u pp_tok=%u lazy_tok=%u str_pool=%u\n",
                        (int)compiled, (int)grew, eng.elf_out_size,
                        eng.fail_reason != NULL ? eng.fail_reason : "none",
                        eng.ident_cap, eng.macro_cap, eng.reloc_cap, eng.patch_cap, eng.sym_cap, eng.fn_sig_cap,
                        eng.lazy_proto_cap, eng.struct_cap, eng.struct_field_cap, eng.pp_tok_cap, eng.lazy_tok_cap,
                        eng.str_pool_cap);
            }
        }
        else
        {
            fprintf(stderr, "FAIL: medium compact growth init=%d source generation failed at %llu bytes\n",
                    (int)init_ok, (unsigned long long)pos);
        }
        wf_engine_destroy(&eng);
    }
    return ok;
}

static bool wf_test_dense_front_alloc_failures(void)
{
    char tmp_dir[] = "/tmp/wf_alloc_fail_XXXXXX";
    const bool have_tmp = mkdtemp(tmp_dir) != NULL;
    bool ok = have_tmp;

    // 1. Exhaust slab before label_off growth: wf_encode_flush and wf_flush_and_patch_tile must fail cleanly
    //    without indexing past compact label_off[label_off_cap] for branches, fn_fixups, label_data_fixups, or
    //    eh_pending, and wf_write_elf_file must refuse to create an object file.
    if (ok && wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_MEDIUM_UNIT))
    {
        bool step_ok = eng.label_off_cap == 4096u;
        const uint32_t hi_lbl = eng.label_off_cap;
        wf_eh_note_pending_cold(&eng, hi_lbl, 0u, 0u, 0u);
        step_ok = step_ok && !eng.failed && eng.eh_pending_count == 1u;
        eng.use_dense_huge = false;
        eng.slab.used = eng.slab.size;
        eng.label_count = hi_lbl + 1u;
        wf_mop_put(&eng, 0u, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)hi_lbl));
        eng.mop_count = 1u;
        eng.patches[0] = (WfBranchPatch){ .text_off = 0u, .label_id = hi_lbl };
        eng.patch_count = 1u;
        eng.fn_fixups[0] = (WfFnSymFixup){ .sym_idx = 0u, .start_lbl = 0u, .end_lbl = hi_lbl };
        eng.fn_fixup_count = 1u;
        eng.label_data_fixups[0] = (WfLabelDataFixup){
            .add = 0,
            .data_off = 0u,
            .data_reloc_idx = UINT32_MAX,
            .label_a = (uint16_t)hi_lbl,
            .label_b = 0u,
            .width = 8u,
            .is_unsigned = false,
            .is_tls = false,
        };
        eng.label_data_fixup_count = 1u;
        wf_flush_and_patch_tile(&eng);
        char obj_path[192];
        (void)snprintf(obj_path, sizeof(obj_path), "%s/lbl_fail.o", tmp_dir);
        const bool wrote_obj = wf_write_elf_file(&eng, obj_path);
        struct stat st;
        const bool obj_exists = stat(obj_path, &st) == 0;
        (void)unlink(obj_path);
        step_ok = step_ok && eng.failed && eng.label_off_cap == 4096u && eng.patch_count == 0u &&
                  eng.fn_fixup_count == 0u && eng.label_data_fixup_count == 0u && eng.eh_pending_count == 0u &&
                  eng.label_count == 0u && eng.raw_reloc_count == 0u && !wrote_obj && !obj_exists;
        if (!step_ok)
        {
            fprintf(stderr, "FAIL: dense front label_off flush failure path (failed=%d cap=%u pc=%u fc=%u ldc=%u ehc=%u lc=%u wo=%d oe=%d)\n",
                    (int)eng.failed, eng.label_off_cap, eng.patch_count, eng.fn_fixup_count,
                    eng.label_data_fixup_count, eng.eh_pending_count, eng.label_count, (int)wrote_obj, (int)obj_exists);
            ok = false;
        }
        wf_engine_destroy(&eng);
    }
    else
    {
        ok = false;
    }

    // 2. Direct wf_encode_flush_sib_cold label_off growth failure must set eng.failed without OOB indexing.
    if (ok && wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_MEDIUM_UNIT))
    {
        bool step_ok = eng.label_off_cap == 4096u;
        eng.use_dense_huge = false;
        eng.slab.used = eng.slab.size;
        const uint32_t hi_lbl = eng.label_off_cap;
        memset(eng.mops, 0, 16u * sizeof(uint64_t));
        wf_mop_put(&eng, 0u, wf_mop_pack(WF_MOP_LABEL, 0u, 0u, 0u, 0u, BUSTER_WF_MOP_FLAG_LABEL, (int32_t)hi_lbl));
        uint32_t pc = 0u;
        uint32_t rc = 0u;
        const uint32_t end_pos = wf_encode_flush_sib_cold(
            &eng, 0u, 0u, 0u, 0u, _mm512_setzero_si512(), _mm512_setzero_si512(), _mm_setzero_si128(), &pc, &rc);
        step_ok = step_ok && eng.failed && eng.label_off_cap == 4096u && end_pos == 0u && pc == 0u && rc == 0u;
        if (!step_ok)
        {
            fprintf(stderr, "FAIL: dense front sib label_off growth failure path (failed=%d cap=%u pos=%u pc=%u rc=%u)\n",
                    (int)eng.failed, eng.label_off_cap, end_pos, pc, rc);
            ok = false;
        }
        wf_engine_destroy(&eng);
    }
    else
    {
        ok = false;
    }

    // 3. Exhaust slab before wf_emit_raw_reloc_cold AND direct wf_drain_raw_relocs_cold with compact label_off.
    if (ok && wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_MEDIUM_UNIT))
    {
        bool step_ok = eng.label_off_cap == 4096u;
        eng.use_dense_huge = false;
        eng.slab.used = eng.slab.size;
        static const uint8_t raw4[4] = { 0x90u, 0x90u, 0x90u, 0x90u };
        wf_emit_raw_reloc_cold(&eng, raw4, 4u, 0u, 1u, 0, R_X86_64_PC32);
        step_ok = step_ok && eng.failed && eng.raw_reloc_count == 0u && eng.label_off_cap == 4096u;
        wf_flush_and_patch_tile(&eng);
        step_ok = step_ok && eng.failed && eng.raw_reloc_count == 0u;
        eng.failed = false;
        eng.fail_reason = NULL;
        eng.raw_reloc_count = 1u;
        wf_drain_raw_relocs_cold(&eng);
        step_ok = step_ok && eng.failed && eng.raw_reloc_count == 0u && eng.tls_reloc_count == 0u && eng.label_off_cap == 4096u;
        if (!step_ok)
        {
            fprintf(stderr, "FAIL: dense front raw_reloc label_off growth failure path (failed=%d rc=%u trc=%u cap=%u)\n",
                    (int)eng.failed, eng.raw_reloc_count, eng.tls_reloc_count, eng.label_off_cap);
            ok = false;
        }
        wf_engine_destroy(&eng);
    }
    else
    {
        ok = false;
    }

    // 4. Direct wf_label_data_resolve_cold and wf_encode_resolve_eh_pending_cold must reject out-of-range label IDs.
    if (ok && wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_MEDIUM_UNIT))
    {
        bool step_ok = eng.label_off_cap == 4096u;
        eng.label_data_fixups[0] = (WfLabelDataFixup){
            .add = 0,
            .data_off = 0u,
            .data_reloc_idx = UINT32_MAX,
            .label_a = (uint16_t)eng.label_off_cap,
            .label_b = 0u,
            .width = 8u,
            .is_unsigned = false,
            .is_tls = false,
        };
        eng.label_data_fixup_count = 1u;
        wf_label_data_resolve_cold(&eng);
        step_ok = step_ok && eng.failed && eng.label_data_fixup_count == 0u;
        eng.failed = false;
        eng.fail_reason = NULL;
        wf_eh_note_pending_cold(&eng, eng.label_off_cap, 0u, 0u, 0u);
        wf_encode_resolve_eh_pending_cold(&eng);
        step_ok = step_ok && eng.failed && eng.eh_pending_count == 0u && eng.eh_event_count == 0u;
        if (!step_ok)
        {
            fprintf(stderr, "FAIL: dense front direct label_data/eh_pending guard (failed=%d ldc=%u ehc=%u ehec=%u)\n",
                    (int)eng.failed, eng.label_data_fixup_count, eng.eh_pending_count, eng.eh_event_count);
            ok = false;
        }
        wf_engine_destroy(&eng);
    }
    else
    {
        ok = false;
    }

    // 5. Exhaust slab under dep_track: lazy WfDepBuf failure must fail compilation and refuse both .d and .o output.
    if (ok && wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_MEDIUM_UNIT))
    {
        bool step_ok = eng.dep == NULL;
        eng.dep_track = true;
        eng.use_dense_huge = false;
        eng.slab.used = eng.slab.size;
        static const char tiny_src[] = "int dep_fail_fn(void) { return 7; }\n";
        const uint64_t slen = sizeof(tiny_src) - 1u;
        memcpy(eng.src_arena, tiny_src, slen);
        memset(eng.src_arena + slen, 0, BUSTER_WF_SRC_PAD);
        eng.src = eng.src_arena;
        eng.src_len = slen;
        eng.src_mapped_len = 0u;
        eng.src_arena_used = 4096u;
        wf_init_src_frame_0(&eng, "<dep_fail>", slen);
        const bool compiled = wf_compile_memory(&eng, false);
        char dep_path[192];
        char obj_path[192];
        (void)snprintf(dep_path, sizeof(dep_path), "%s/dep_fail.d", tmp_dir);
        (void)snprintf(obj_path, sizeof(obj_path), "%s/dep_fail.o", tmp_dir);
        WfCli cli;
        memset(&cli, 0, sizeof(cli));
        cli.tool = "buster-wf";
        cli.dep_write = true;
        const bool wrote_dep = wf_cli_write_depfile_ex(&cli, &eng, "<dep_fail>", obj_path, dep_path, NULL);
        const bool wrote_obj = wf_write_elf_file(&eng, obj_path);
        struct stat st;
        const bool dep_exists = stat(dep_path, &st) == 0;
        const bool obj_exists = stat(obj_path, &st) == 0;
        (void)unlink(dep_path);
        (void)unlink(obj_path);
        step_ok = step_ok && !compiled && eng.failed && eng.dep == NULL &&
                  !wrote_dep && !dep_exists && !wrote_obj && !obj_exists;
        if (!step_ok)
        {
            fprintf(stderr, "FAIL: dense front dep_track OOM path (compiled=%d failed=%d dep=%p wd=%d de=%d wo=%d oe=%d)\n",
                    (int)compiled, (int)eng.failed, (void*)eng.dep, (int)wrote_dep, (int)dep_exists,
                    (int)wrote_obj, (int)obj_exists);
            ok = false;
        }
        wf_engine_destroy(&eng);
    }
    else
    {
        ok = false;
    }

    // 6. Direct dependency helpers (note, mark_sys_local, note_reinclude, note_variant) must all mark eng.failed on OOM.
    if (ok && wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_BATCH))
    {
        WfHdrReplayPool* const pool = wf_hdr_pool_ensure_cold(&eng);
        bool step_ok = pool != NULL && wf_hr_ensure_dep_files_cold(pool, 1u);
        if (step_ok)
        {
            const char* const pstr = "replay_dep.h";
            const uint32_t plen = 12u;
            const uint32_t poff = wf_vfs_arena_copy_str_cold(&eng, (const uint8_t*)pstr, plen);
            step_ok = poff != 0u;
            if (step_ok)
            {
                pool->vars[0].ip_start = 0u;
                pool->vars[0].ip_count = 0u;
                pool->var_dep_file_start[0] = 0u;
                pool->var_dep_file_count[0] = 1u;
                pool->dep_files[0] = (WfDepExtra){
                    .path_off = poff,
                    .path_len = plen,
                    .sys = 0u,
                    .local = 0u,
                    .parent = -1,
                };
                eng.dep_track = true;
                eng.use_dense_huge = false;
                eng.slab.used = eng.slab.size;

                wf_dep_note_cold(&eng, "missing_dep.h", 13u, false, -1);
                const bool note_failed = eng.failed && eng.dep == NULL && eng.dep_extra_count == 0u;

                eng.failed = false;
                eng.fail_reason = NULL;
                wf_dep_mark_sys_local_cold(&eng, 0u, false);
                const bool mark_failed = eng.failed && eng.dep == NULL;

                eng.failed = false;
                eng.fail_reason = NULL;
                WfHdrCacheEntry re_ce;
                memset(&re_ce, 0, sizeof(re_ce));
                re_ce.path_off = poff;
                re_ce.path_len = plen;
                re_ce.dep_sys = true;
                wf_dep_note_reinclude_cold(&eng, &re_ce, UINT32_MAX);
                const bool re_failed = eng.failed && eng.dep == NULL && eng.dep_extra_count == 0u;

                eng.failed = false;
                eng.fail_reason = NULL;
                wf_dep_note_variant_cold(&eng, pool, 0u, 0u);
                const bool var_failed = eng.failed && eng.dep == NULL && eng.dep_extra_count == 0u;

                step_ok = note_failed && mark_failed && re_failed && var_failed;
                if (!step_ok)
                {
                    fprintf(stderr, "FAIL: dense front direct dep helpers OOM (note=%d mark=%d re=%d var=%d)\n",
                            (int)note_failed, (int)mark_failed, (int)re_failed, (int)var_failed);
                    ok = false;
                }
            }
        }
        if (!step_ok)
        {
            ok = false;
        }
        wf_engine_destroy(&eng);
    }
    else
    {
        ok = false;
    }

    // 7. Transactional wf_hr_ensure_dep_files_cold: cover every partial failure point (start fails, start-only,
    //    start+count without dep_files, and post-init dep_files growth OOM), plus clean success and data preservation.
    if (ok && wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_BATCH))
    {
        WfHdrReplayPool* const pool = wf_hdr_pool_ensure_cold(&eng);
        bool step_ok = pool != NULL && pool->var_dep_file_start == NULL &&
                       pool->var_dep_file_count == NULL && pool->dep_files == NULL;
        if (step_ok)
        {
            const uint64_t orig_used = pool->arena_used;
            const uint64_t one_arr = ((uint64_t)BUSTER_WF_HR_MAX_VARS * sizeof(uint32_t) + 63u) & ~UINT64_C(63);
            const uint64_t tight_0 = (pool->arena_cap - 64u) & ~UINT64_C(63);
            const uint64_t tight_1 = (pool->arena_cap - one_arr - 128u) & ~UINT64_C(63);
            const uint64_t tight_2 = (pool->arena_cap - one_arr * 2u - 128u) & ~UINT64_C(63);
            const uint64_t cut_pts[3] = { tight_0, tight_1, tight_2 };
            for (uint32_t ci = 0u; ci < 3u && step_ok; ci += 1u)
            {
                pool->arena_used = cut_pts[ci];
                const bool partial = wf_hr_ensure_dep_files_cold(pool, 1u);
                step_ok = !partial && pool->var_dep_file_start == NULL && pool->var_dep_file_count == NULL &&
                          pool->dep_files == NULL && pool->dep_file_cap == 0u && pool->arena_used == cut_pts[ci];
            }

            pool->arena_used = orig_used;
            const bool full = wf_hr_ensure_dep_files_cold(pool, 1u);
            step_ok = step_ok && full && pool->var_dep_file_start != NULL && pool->var_dep_file_count != NULL &&
                      pool->dep_files != NULL && pool->dep_file_cap >= 1u;
            if (step_ok)
            {
                WfDepExtra* const old_df = pool->dep_files;
                const uint32_t old_cap = pool->dep_file_cap;
                pool->dep_files[0] = (WfDepExtra){ .path_off = 0x1234u, .path_len = 7u, .sys = 1u, .local = 0u, .parent = -1 };
                pool->dep_file_used = 1u;
                const uint64_t after_init = pool->arena_used;
                const uint64_t tight_grow = (pool->arena_cap - 64u) & ~UINT64_C(63);
                pool->arena_used = tight_grow;
                const bool p3 = wf_hr_ensure_dep_files_cold(pool, old_cap + 1u);
                step_ok = !p3 && pool->dep_files == old_df && pool->dep_file_cap == old_cap &&
                          pool->arena_used == tight_grow && pool->dep_files[0].path_off == 0x1234u;
                pool->arena_used = after_init;
                const bool grown = wf_hr_ensure_dep_files_cold(pool, old_cap + 1u);
                step_ok = step_ok && grown && pool->dep_file_cap > old_cap && pool->dep_files[0].path_off == 0x1234u;
            }
        }
        if (!step_ok)
        {
            fprintf(stderr, "FAIL: dense front transactional wf_hr_ensure_dep_files_cold\n");
            ok = false;
        }
        wf_engine_destroy(&eng);
    }
    else
    {
        ok = false;
    }

    // 8. Transactional wf_hr_grow_toks_cold: exercise all 3 allocation failure points (nk, nd, nb) -> rollback & preserve.
    if (ok && wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_BATCH))
    {
        WfHdrReplayPool* const pool = wf_hdr_pool_ensure_cold(&eng);
        bool step_ok = pool != NULL && pool->tok_cap > 0u;
        if (step_ok)
        {
            uint8_t* const old_k = pool->tok_kind;
            uint32_t* const old_d = pool->tok_data;
            uint32_t* const old_b = pool->tok_data_batch;
            const uint32_t old_cap = pool->tok_cap;
            const uint64_t orig_used = pool->arena_used;
            pool->tok_kind[0] = 0x5au;
            pool->tok_data[0] = 0x11223344u;
            pool->tok_data_batch[0] = 0x55667788u;
            pool->tok_used = 1u;
            const uint64_t ncap = (uint64_t)old_cap * 2u;
            const uint64_t nk_sz = (ncap * sizeof(uint8_t) + 63u) & ~UINT64_C(63);
            const uint64_t nd_sz = (ncap * sizeof(uint32_t) + 63u) & ~UINT64_C(63);
            const uint64_t cut_pts[3] = {
                (pool->arena_cap - 64u) & ~UINT64_C(63),
                (pool->arena_cap - nk_sz - 128u) & ~UINT64_C(63),
                (pool->arena_cap - nk_sz - nd_sz - 128u) & ~UINT64_C(63),
            };
            for (uint32_t ci = 0u; ci < 3u && step_ok; ci += 1u)
            {
                pool->arena_used = cut_pts[ci];
                const bool partial = wf_hr_grow_toks_cold(pool, old_cap + 1u);
                step_ok = !partial && pool->tok_kind == old_k && pool->tok_data == old_d &&
                          pool->tok_data_batch == old_b && pool->tok_cap == old_cap &&
                          pool->arena_used == cut_pts[ci] && pool->tok_kind[0] == 0x5au &&
                          pool->tok_data[0] == 0x11223344u && pool->tok_data_batch[0] == 0x55667788u;
            }
            pool->arena_used = orig_used;
            const bool full = wf_hr_grow_toks_cold(pool, old_cap + 1u);
            step_ok = step_ok && full && pool->tok_cap == (uint32_t)ncap && pool->tok_kind[0] == 0x5au &&
                      pool->tok_data[0] == 0x11223344u && pool->tok_data_batch[0] == 0x55667788u;
        }
        if (!step_ok)
        {
            fprintf(stderr, "FAIL: dense front transactional wf_hr_grow_toks_cold\n");
            ok = false;
        }
        wf_engine_destroy(&eng);
    }
    else
    {
        ok = false;
    }

    // 9. Transactional wf_hr_grow_baked_macs_cold: exercise all 4 allocation failure points (nm, nf, ndh, nid).
    if (ok && wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_BATCH))
    {
        WfHdrReplayPool* const pool = wf_hdr_pool_ensure_cold(&eng);
        bool step_ok = pool != NULL && pool->baked_mac_cap > 0u;
        if (step_ok)
        {
            WfMacro* const old_m = pool->baked_macs;
            WfMacFast* const old_f = pool->baked_mf;
            uint64_t* const old_dh = pool->baked_dh;
            uint32_t* const old_id = pool->baked_ids;
            const uint32_t old_cap = pool->baked_mac_cap;
            const uint64_t orig_used = pool->arena_used;
            pool->baked_macs[0].tok_count = 19u;
            pool->baked_mf[0].fast_tag = 3u;
            pool->baked_dh[0] = UINT64_C(0xdeadbeefcafebabe);
            pool->baked_ids[0] = 4242u;
            pool->baked_mac_used = 1u;
            const uint64_t ncap = (uint64_t)old_cap * 2u;
            const uint64_t nm_sz = (ncap * sizeof(WfMacro) + 63u) & ~UINT64_C(63);
            const uint64_t nf_sz = (ncap * sizeof(WfMacFast) + 63u) & ~UINT64_C(63);
            const uint64_t ndh_sz = (ncap * sizeof(uint64_t) + 63u) & ~UINT64_C(63);
            const uint64_t cut_pts[4] = {
                (pool->arena_cap - 64u) & ~UINT64_C(63),
                (pool->arena_cap - nm_sz - 128u) & ~UINT64_C(63),
                (pool->arena_cap - nm_sz - nf_sz - 128u) & ~UINT64_C(63),
                (pool->arena_cap - nm_sz - nf_sz - ndh_sz - 128u) & ~UINT64_C(63),
            };
            for (uint32_t ci = 0u; ci < 4u && step_ok; ci += 1u)
            {
                pool->arena_used = cut_pts[ci];
                const bool partial = wf_hr_grow_baked_macs_cold(pool, old_cap + 1u);
                step_ok = !partial && pool->baked_macs == old_m && pool->baked_mf == old_f &&
                          pool->baked_dh == old_dh && pool->baked_ids == old_id && pool->baked_mac_cap == old_cap &&
                          pool->arena_used == cut_pts[ci] && pool->baked_ids[0] == 4242u &&
                          pool->baked_dh[0] == UINT64_C(0xdeadbeefcafebabe);
            }
            pool->arena_used = orig_used;
            const bool full = wf_hr_grow_baked_macs_cold(pool, old_cap + 1u);
            step_ok = step_ok && full && pool->baked_mac_cap == (uint32_t)ncap &&
                      pool->baked_macs[0].tok_count == 19u && pool->baked_mf[0].fast_tag == 3u &&
                      pool->baked_dh[0] == UINT64_C(0xdeadbeefcafebabe) && pool->baked_ids[0] == 4242u;
        }
        if (!step_ok)
        {
            fprintf(stderr, "FAIL: dense front transactional wf_hr_grow_baked_macs_cold\n");
            ok = false;
        }
        wf_engine_destroy(&eng);
    }
    else
    {
        ok = false;
    }

    // 10. Generic wf_hr_grow_arr_cold OOM: preserves existing pointer, capacity, arena_used, and entries, then grows cleanly.
    if (ok && wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_BATCH))
    {
        WfHdrReplayPool* const pool = wf_hdr_pool_ensure_cold(&eng);
        bool step_ok = pool != NULL && pool->dep_cap > 0u;
        if (step_ok)
        {
            WfHdrDep* const old_deps = pool->deps;
            const uint32_t old_cap = pool->dep_cap;
            const uint64_t orig_used = pool->arena_used;
            pool->deps[0] = (WfHdrDep){
                .name_off = 99u,
                .hash = 0xabcdef01u,
                .batch_id = 77u,
                .name_len = 5u,
                .kind = 1u,
                .pad = 0u,
                .def_hash = UINT64_C(0x13579bdf2468ace0),
            };
            pool->dep_used = 1u;
            const uint64_t tight = (pool->arena_cap - 64u) & ~UINT64_C(63);
            pool->arena_used = tight;
            const bool fail_grow = wf_hr_grow_arr_cold(
                pool, (void**)&pool->deps, &pool->dep_cap, pool->dep_used, old_cap + 1u, BUSTER_WF_HR_MAX_DEPS, sizeof(WfHdrDep));
            step_ok = !fail_grow && pool->deps == old_deps && pool->dep_cap == old_cap &&
                      pool->arena_used == tight && pool->deps[0].hash == 0xabcdef01u;
            pool->arena_used = orig_used;
            const bool ok_grow = wf_hr_grow_arr_cold(
                pool, (void**)&pool->deps, &pool->dep_cap, pool->dep_used, old_cap + 1u, BUSTER_WF_HR_MAX_DEPS, sizeof(WfHdrDep));
            step_ok = step_ok && ok_grow && pool->dep_cap == old_cap * 2u &&
                      pool->deps[0].hash == 0xabcdef01u && pool->deps[0].def_hash == UINT64_C(0x13579bdf2468ace0);
        }
        if (!step_ok)
        {
            fprintf(stderr, "FAIL: dense front wf_hr_grow_arr_cold OOM path\n");
            ok = false;
        }
        wf_engine_destroy(&eng);
    }
    else
    {
        ok = false;
    }

    if (have_tmp)
    {
        (void)rmdir(tmp_dir);
    }
    if (ok)
    {
        printf("wf_test_dense_front_alloc_failures: 10/10 PASS (flush/sib/raw_reloc/label_data/eh_pending, dep_track compile+helpers, hdr dep_files/toks/baked_macs/arr)\n");
    }
    return ok;
}

// Members behind _Atomic pointers (#5754), whose struct numbers stand for the pointers, while the compact tables of structs and members
// grow (#5349) and where they can't. A number that no struct has is never followed.
static bool wf_test_atomic_members(void)
{
    enum
    {
        STRUCTS = 320,
        MEMBERS = 16,
    };
    bool ok = wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_MEDIUM_UNIT);
    if (ok)
    {
        const uint32_t struct_cap = eng.struct_cap;
        const uint32_t memb_mask = eng.memb_mask;
        char* const dst = (char*)eng.src_arena;
        const uint64_t cap = UINT64_C(1) << 20;
        uint64_t pos = 0u;
        bool fits = true;
        // The first struct is used in front of all others, and again behind them.
        for (uint32_t i = 0u; fits && i < STRUCTS; i += 1u)
        {
            fits = wf_test_medium_emit(dst, cap, &pos, "struct S%u { char pad[%u];", i, i + 1u);
            for (uint32_t m = 0u; fits && m < MEMBERS; m += 1u)
            {
                fits = wf_test_medium_emit(dst, cap, &pos, " int m%u;", m);
            }
            fits = fits && wf_test_medium_emit(dst, cap, &pos, " }; struct S%u* _Atomic p%u; int first%u(void) { return p%u->m0 + (*p%u).m15; }\n", i, i, i, i, i);
        }
        fits = fits && wf_test_medium_emit(dst, cap, &pos, "int again(void) { return p0->m3 + (++p0)->m15 + p%u->m9; }\n", STRUCTS - 1u);
        memset(eng.src_arena + pos, 0, BUSTER_WF_SRC_PAD);
        eng.src = eng.src_arena;
        eng.src_len = pos;
        eng.src_mapped_len = 0u;
        eng.src_arena_used = (uint32_t)(((pos + 4095u) & ~UINT64_C(4095)) + 4096u);
        wf_init_src_frame_0(&eng, "<atomic_members>", pos);
        const bool compiled = fits && wf_compile_memory(&eng, false);
        const bool grew = eng.struct_cap > struct_cap && eng.memb_mask > memb_mask;
        // Each pointer's number gives what its struct's does, as m9's offset says which one that is.
        const uint32_t m9 = wf_intern_one(&eng, (const uint8_t*)"m9", 2u, NULL);
        uint32_t right = 0u;
        for (uint32_t sid = 1u; compiled && sid <= eng.struct_count; sid += 1u)
        {
            const uint32_t to = wf_atomic_pointee_sid(&eng, sid);
            uint32_t fi = 0u;
            uint32_t direct_fi = 0u;
            const WfVal by_pointer = wf_member_lookup_l2_fi(&eng, (sid << 19) | m9, &fi);
            right += to != 0u && by_pointer == wf_member_lookup_l2_fi(&eng, (to << 19) | m9, &direct_fi) && fi == direct_fi && fi != 0u &&
                             by_pointer == wf_member_lookup_l2(&eng, (sid << 19) | m9)
                         ? 1u
                         : 0u;
        }
        // The entry behind the last one, which the table has room for, says that it stands for an atomic pointer to the first struct.
        const uint32_t past = eng.struct_count + 1u;
        bool held = past < eng.struct_cap;
        if (held)
        {
            const WfStructInfo was = eng.structs[past];
            eng.structs[past] = (WfStructInfo){ .vec_elem_ty = BUSTER_WF_TY_DEEP_POINTER | (1u << BUSTER_WF_TY_ID_SHIFT), .overlap_flags = BUSTER_WF_STRUCT_STANDS_IN, .complete = true };
            const uint32_t behind = BUSTER_WF_TY_STRUCT | (past << BUSTER_WF_TY_ID_SHIFT);
            held = wf_atomic_pointee_sid(&eng, past) == 0u && wf_atomic_pointee_sid(&eng, 0u) == 0u && wf_ty_fresh(&eng, behind) == behind;
            eng.structs[past] = was;
        }
        ok = compiled && grew && right == STRUCTS && held;
        if (!ok)
        {
            fprintf(stderr, "FAIL: wf_test_atomic_members: compiled=%d grew=%d right=%u held=%d past=%u of %u reason=%s\n", (int)compiled, (int)grew, right, (int)held, past,
                    eng.struct_cap, eng.fail_reason != NULL ? eng.fail_reason : "none");
        }
        wf_engine_destroy(&eng);
    }
    else
    {
        fprintf(stderr, "FAIL: wf_test_atomic_members: no engine for the tables that grow\n");
    }
    const bool again = wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_MEDIUM_UNIT);
    if (again)
    {
        // No room for a larger table: the last numbers are taken, and then the compile fails and 0 stands for nothing.
        eng.use_dense_huge = false;
        eng.slab.used = eng.slab.size;
        const uint32_t room = eng.struct_cap - 1u - eng.struct_count;
        uint32_t made = 0u;
        uint32_t word = 0u;
        for (uint32_t to = 1u; !eng.failed && to <= room + 1u; to += 1u)
        {
            word = wf_ty_atomic_pointer_cold(&eng, BUSTER_WF_TY_DEEP_POINTER | (to << BUSTER_WF_TY_ID_SHIFT)); // to the struct with this number
            made += eng.failed ? 0u : 1u;
        }
        const uint32_t sid = (word & BUSTER_WF_TY_SID_MASK) >> BUSTER_WF_TY_ID_SHIFT;
        const bool full = eng.failed && made == room && sid == 0u && eng.structs[0].overlap_flags == 0u && wf_atomic_pointee_sid(&eng, sid) == 0u;
        ok = ok && full;
        if (!full)
        {
            fprintf(stderr, "FAIL: wf_test_atomic_members, a full table: failed=%d made=%u of %u sid=%u reason=%s\n", (int)eng.failed, made, room, sid,
                    eng.fail_reason != NULL ? eng.fail_reason : "none");
        }
        wf_engine_destroy(&eng);
    }
    else
    {
        fprintf(stderr, "FAIL: wf_test_atomic_members: no engine for the full table\n");
        ok = false;
    }
    if (ok)
    {
        printf("wf_test_atomic_members: PASS (%u structs behind atomic pointers in tables that grow, a full table, and a number past the end)\n", (uint32_t)STRUCTS);
    }
    return ok;
}

// #6114: the notes of an initializer inside another one go when it ends, and the outer one's are all found again: under
// the same list as the inner ones, when an inner one was about the same object, and at two depths.
static bool wf_test_init_notes(void)
{
    bool ok = wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES);
    if (ok)
    {
        const uint32_t sid = 3u;
        const uint32_t bucket = wf_init_note_list(64);
        int32_t alike[3]; // other bases in the bucket of base 64
        uint32_t found = 0u;
        for (int32_t base = 72; found < 3u; base += 8)
        {
            if (wf_init_note_list(base) == bucket)
            {
                alike[found] = base;
                found += 1u;
            }
        }
        wf_init_note(&eng, 64, sid, 10u);
        wf_init_note(&eng, alike[0], sid, 11u);
        wf_init_note(&eng, 64, sid, 12u);
        uint32_t from[2];
        uint32_t count[2];
        for (uint32_t depth = 0u; depth < 2u; depth += 1u)
        {
            from[depth] = eng.init_note_from;
            count[depth] = eng.init_note_count;
            eng.init_note_from = eng.init_note_count;
            wf_init_note(&eng, alike[1u + depth], sid, 20u);
            wf_init_note(&eng, 64, sid, 21u + depth);
            ok = ok && wf_init_note_find(&eng, alike[0], sid, 0u, 0u) == 0u && wf_init_note_find(&eng, 64, sid, 0u, 0u) == eng.init_note_count;
            wf_init_note_forget_cold(&eng, NULL, 0u, 64, 8u);
        }
        for (uint32_t depth = 2u; depth > 0u; depth -= 1u)
        {
            eng.init_note_from = from[depth - 1u];
            wf_init_note_rewind(&eng, count[depth - 1u]);
        }
        const uint32_t last = wf_init_note_find(&eng, 64, sid, 0u, 0u);
        ok = ok && eng.init_note_count == 3u && last == 3u && eng.init_notes->at[2].fi == 12u && wf_init_note_find(&eng, 64, sid, 0u, last) == 1u &&
             wf_init_note_find(&eng, 64, sid, 0u, 1u) == 0u && wf_init_note_find(&eng, alike[0], sid, 0u, 0u) == 2u &&
             wf_init_note_find(&eng, alike[1], sid, 0u, 0u) == 0u && wf_init_note_find(&eng, alike[2], sid, 0u, 0u) == 0u;
        wf_init_note_rewind(&eng, 0u);
        ok = ok && eng.init_notes->heads[bucket] == 0u && !eng.failed;
        if (!ok)
        {
            fprintf(stderr, "FAIL: init notes: the last one of the outer initializer is %u, and 3 are kept of %u\n", last, eng.init_note_count);
        }
        wf_engine_destroy(&eng);
    }
    return ok;
}

// The bytes that eng's micro-ops load and store through rbx, as bits from byte DISP on. False when one of them starts before
// that byte or a second store takes a byte again.
static bool wf_test_bytes_touched(int32_t disp, uint32_t* loaded, uint32_t* stored)
{
    bool ok = true;
    *loaded = 0u;
    *stored = 0u;
    for (uint32_t i = 0u; i < eng.mop_count; i += 1u)
    {
        const uint64_t mop = eng.mops[i];
        const uint32_t op = (uint32_t)mop & 63u;
        const uint32_t log2 = (uint32_t)(mop >> 6) & 3u;
        const bool raw = ((mop >> 20) & BUSTER_WF_MOP_FLAG_RAW) != 0u;
        const bool loads = !raw && (op == WF_MOP_LOAD_DISP8U || op == WF_MOP_LOAD_DISP16U || op == WF_MOP_LOAD_DISP);
        const bool stores = !raw && (op == WF_MOP_STORE_DISP8 || op == WF_MOP_STORE_DISP16 || op == WF_MOP_STORE_DISP);
        if (loads || stores)
        {
            const uint32_t bytes = op == WF_MOP_LOAD_DISP8U || op == WF_MOP_STORE_DISP8 ? 1u : (op == WF_MOP_LOAD_DISP16U || op == WF_MOP_STORE_DISP16 ? 2u : 1u << log2);
            const int32_t at = (int32_t)(uint32_t)(mop >> 32) - disp;
            const uint32_t bits = at >= 0 && at < 16 ? ((1u << bytes) - 1u) << at : 0u;
            ok = ok && bits != 0u && ((mop >> 12) & 15u) == WF_REG_RBX && (!stores || (*stored & bits) == 0u);
            *loaded |= loads ? bits : 0u;
            *stored |= stores ? bits : 0u;
        }
    }
    return ok;
}

// Whether the type word TY is that of a field of WIDTH bits from bit OFF on whose access has BYTES bytes of the 1 << LOG2 that
// its declared type has, whether it is no other field's, and whether what -O0 emits for the field takes the bytes that the
// word says: all of them in a load and in a store, each stored once, and none beside them.
static bool wf_test_bit_field(uint8_t* seen, uint32_t ty, uint32_t log2, uint32_t bytes, uint32_t off, uint32_t width)
{
    enum
    {
        DISP = 40,
    };
    const uint32_t own = (off + width + 7u) / 8u;
    const uint32_t size = own > bytes ? own : bytes; // one that crosses its unit's end takes the byte behind it (#5558)
    const uint32_t all = (1u << size) - 1u;
    const uint32_t key = (((ty >> 8) & 4095u) << 3) | (ty & 7u);
    const WfVal field = wf_val_pack(WF_REG_RBX, BUSTER_WF_VAL_LVAL, ty, DISP);
    uint32_t loaded = 0u;
    uint32_t stored = 0u;
    bool ok = wf_ty_is_bitfield(ty) && wf_ty_bf_off(ty) == off && wf_ty_bf_width(ty) == width && wf_ty_bf_bytes(ty) == bytes && wf_ty_bf_size(ty) == size &&
              wf_ty_bf_is_narrow(ty) == (bytes < 1u << log2) && wf_ty_strip_bitfield(ty) == (ty & 7u) && wf_ty_size_log2(ty) == log2 && seen[key] == 0u;
    seen[key] = 1u;
    eng.mop_count = 0u;
    wf_emit_bitfield_load_cold(&eng, field, WF_REG_RAX);
    ok = ok && wf_test_bytes_touched(DISP, &loaded, &stored) && loaded == all && stored == 0u;
    eng.mop_count = 0u;
    wf_emit_bitfield_store_cold(&eng, field, WF_REG_RAX);
    ok = ok && wf_test_bytes_touched(DISP, &loaded, &stored) && stored == all && (loaded & ~all) == 0u;
    if (size == bytes && bytes <= 4u && bytes != 3u) // as the assignment asks
    {
        eng.mop_count = 0u;
        (void)wf_emit_bitfield_store_imm_cold(&eng, field, wf_val_pack(0u, BUSTER_WF_VAL_IMM, wf_ty_scalar(2u, false), 1), WF_REG_RAX);
        ok = ok && wf_test_bytes_touched(DISP, &loaded, &stored) && stored == all && (loaded & ~all) == 0u;
    }
    eng.mop_count = 0u;
    if (!ok)
    {
        fprintf(stderr, "FAIL: a bit-field of %u bits from bit %u on in %u of %u bytes: word %#x, read as %u bits from %u on in %u, loads %#x, stores %#x\n", width,
                off, bytes, 1u << log2, ty, wf_ty_bf_width(ty), wf_ty_bf_off(ty), wf_ty_bf_bytes(ty), loaded, stored);
    }
    return ok;
}

// #6255: every bit-field that a type word can hold: in its type's unit, across the end of that (#5558), and in fewer bytes
// (#6006). wf_opt_b1_test's [bit-fields] suite does the same with the layout and the optimizer's code.
static bool wf_test_bit_field_words(void)
{
    static uint8_t seen[1u << 15];
    uint32_t count = 0u;
    bool ok = wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES);
    for (uint32_t k = 0u; k < 8u && ok; k += 1u)
    {
        const uint32_t log2 = k >> 1;
        const uint32_t unit = 8u << log2;
        const uint32_t base = wf_ty_scalar(log2, (k & 1u) != 0u);
        for (uint32_t width = 1u; width <= unit; width += 1u)
        {
            for (uint32_t off = 0u; off < unit; off += 1u)
            {
                if (off + width <= unit || off < 8u)
                {
                    ok = wf_test_bit_field(seen, wf_ty_make_bitfield(base, off, width), log2, unit / 8u, off, width) && ok;
                    count += 1u;
                }
                for (uint32_t bytes = 1u; bytes < unit / 8u; bytes += 1u)
                {
                    const bool one = (bytes & (bytes - 1u)) == 0u;
                    if (one ? off + width <= bytes * 8u : off < 8u && (off + width + 7u) / 8u == bytes)
                    {
                        ok = wf_test_bit_field(seen, wf_ty_make_narrow_bitfield(base, bytes, off, width), log2, bytes, off, width) && ok;
                        count += 1u;
                    }
                }
            }
        }
    }
    if (ok)
    {
        printf("wf_test_bit_field_words: %u fields, each with a type word of its own and -O0's accesses inside what it says\n", count);
        wf_engine_destroy(&eng);
    }
    return ok;
}

#if BUSTER_WF_ENABLE_TRACE
// #6179: how many relocations a unit's static initializers look at to find one to replace. An array of `count` literals
// that hold addresses, of known size or not, must look at a few a literal at most: a search of the unit's table for
// each would look at `count` times as many. The third array is longer than a tile. Replacing an address in the same
// object still searches, which the last case shows the counter to count.
static bool wf_test_literal_relocs(void)
{
    static const char* const heads[4] = { "struct S* q[] = {", "struct S* q[2000] = {", "struct S* q[] = {", "struct S* q[] = { [1] = &g, [0] = &g, [0] = &g," };
    static const uint32_t counts[4] = { 2000u, 2000u, 8000u, 0u };
    bool ok = true;
    for (uint32_t c = 0u; c < 4u && ok; c += 1u)
    {
        const uint32_t count = counts[c];
        WfCensus census;
        memset(&census, 0, sizeof(census));
        ok = wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES);
        if (ok)
        {
            char* const dst = (char*)eng.src_arena;
            const uint64_t cap = BUSTER_WF_VFS_ARENA_BASE - 8192u;
            uint64_t pos = 0u;
            ok = wf_test_medium_emit(dst, cap, &pos, "struct S { char* a; int* b; } g;\n%s\n", heads[c]);
            for (uint32_t i = 0u; ok && i < count; i += 1u)
            {
                ok = wf_test_medium_emit(dst, cap, &pos, "&(struct S){ \"x\", &(int){ %u } },\n", i);
            }
            ok = ok && wf_test_medium_emit(dst, cap, &pos, "};\n");
            memset(eng.src_arena + pos, 0, BUSTER_WF_SRC_PAD);
            eng.src = eng.src_arena;
            eng.src_len = pos;
            eng.src_mapped_len = 0u;
            eng.src_arena_used = (uint32_t)(((pos + 4095u) & ~UINT64_C(4095)) + 4096u);
            eng.census = &census;
            wf_init_src_frame_0(&eng, "<literal_relocs>", pos);
            ok = ok && wf_compile_memory(&eng, false);
            const uint32_t relocs = eng.data_reloc_count;
            const bool right = count != 0u ? relocs == 3u * count && census.data_reloc_seen <= 4u * count : relocs == 2u && census.data_reloc_seen != 0u;
            if (!ok || !right)
            {
                fprintf(stderr, "FAIL: literal relocs, case %u: %llu looked at for %u (%s)\n", c, (unsigned long long)census.data_reloc_seen,
                        relocs, eng.fail_reason != NULL ? eng.fail_reason : "compiled");
            }
            ok = ok && right;
            eng.census = NULL;
            wf_engine_destroy(&eng);
        }
    }
    return ok;
}
#endif

#if BUSTER_WF_ENABLE_TRACE
// #6114: an initializer that replaces values looks only at the relocations and notes that the element at hand has, not at
// the table's: 2,000 elements of each kind look at a few each. #6254: so does an array that outer designators come back to,
// which sets every element by the first text and then every one by the second, if there is one. A unit
// looks at some relocations before it makes an index of them.
static bool wf_test_replaced_values(void)
{
    static const char* const elements[24][3] = {
        { "struct P", "{ &x, &y, .a = &y }", NULL },
        { "struct P*", "&(struct P){ &x, &(int){ 1 }, .a = &y }", NULL },
        { "struct Q", "{ .i = { &x, &y }, .i = { &y, &x } }", NULL },
        { "struct Q", "{ .i = { &x }, .j = { &x }, .i = { &y } }", NULL },
        { "struct R", "{ { [0 ... 3] = &x } }", NULL },
        { "struct R", "{ { [0 ... 3] = &(int){ 1 } } }", NULL },
        { "struct R", "{ { [0 ... 3] = &x, [1 ... 2] = &y } }", NULL },
        { "struct Q", "{ .r = { [0 ... 1] = { &x, &y } } }", NULL },
        { "struct U", "{ .d = 1, .q = { 2 }, .a = 3 }", NULL },
        { "struct U", "{ .d = 1, .q = { 2 }, .q = { 3 } }", NULL },
        { "struct U", "[%1$u].d = 1, [%1$u] = { .a = 2 }", NULL },
        { "struct U", "[%1$u].d = 1", "[%1$u] = { .a = 2 }" },
        { "struct U", "[%1$u].d = 1", "[%2$u] = { .a = 2 }" },
        { "struct U", "[3].d = 1, [3] = { .a = 2 }", NULL },
        { "struct U", "[0].d = 1, [0] = { .a = 2 }", NULL },
        { "struct P", "[%1$u].a = &x, [%1$u] = { .b = &y }", NULL },
        { "struct P", "[%1$u].a = &x", "[%2$u] = { &y, .a = &x }" },
        { "struct P", "[%1$u] = { &x, &y }", "[%1$u] = (struct P){ &y, .a = &x }" },
        { "struct P", "[%1$u * 2 ... %1$u * 2 + 1].a = &x", "[%1$u * 2 ... %1$u * 2 + 1] = { .b = &y }" },
        { "int*", "[%2$u] = &x", NULL },
        { "int*", "[%1$u] = &x", "[%1$u] = 0" },
        { "struct V", "[%1$u * 2 ... %1$u * 2 + 1].z = 1", "[%1$u * 2 ... %1$u * 2 + 1].u = { .a = 2 }" },
        { "struct V", "[%1$u * 2 ... %1$u * 2 + 1].u.d = 1", "[%1$u * 2 ... %1$u * 2 + 1].u = { .a = 2 }" },
        { "struct V", "[%1$u * 2 ... %1$u * 2 + 1].w[0 ... 1].d = 1", "[%1$u * 2 ... %1$u * 2 + 1].w[0 ... 1] = { .a = 2 }" },
    };
    const uint32_t count = 2000u;
    bool ok = true;
    for (uint32_t c = 0u; c < 24u && ok; c += 1u)
    {
        WfCensus census;
        memset(&census, 0, sizeof(census));
        ok = wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES);
        if (ok)
        {
            char* const dst = (char*)eng.src_arena;
            const uint64_t cap = BUSTER_WF_VFS_ARENA_BASE - 8192u;
            uint64_t pos = 0u;
            ok = wf_test_medium_emit(dst, cap, &pos, "int x, y;\nstruct P { int* a; int* b; };\nstruct Q { union { struct { struct P i, j; }; struct P r[2]; }; };\n"
                                                     "struct R { int* p[4]; };\nstruct U { int k; union { struct { int a, b; }; struct { struct { int c; } q; int d; }; }; };\n"
                                                     "struct V { struct U u; int z; struct U w[2]; };\n%s v[] = {\n", elements[c][0]);
            for (uint32_t i = 0u; ok && i < (elements[c][2] != NULL ? 2u : 1u) * count; i += 1u)
            {
                // %1$u is the element from the first on, %2$u from the last on.
                const char* const text = elements[c][1u + i / count];
                const char* place = NULL;
                char number[12];
                for (const char* rest = text; ok && rest != NULL; rest = place != NULL ? place + 2 : NULL)
                {
                    place = strstr(rest, "$u");
                    snprintf(number, sizeof(number), "%u", place != NULL && place[-1] == '2' ? count - 1u - i % count : i % count);
                    ok = wf_test_medium_emit(dst, cap, &pos, "%.*s%s", place != NULL ? (int)(place - rest) - 2 : (int)strlen(rest), rest,
                                             place != NULL ? number : ",\n");
                }
            }
            ok = ok && wf_test_medium_emit(dst, cap, &pos, "};\n");
            memset(eng.src_arena + pos, 0, BUSTER_WF_SRC_PAD);
            eng.src = eng.src_arena;
            eng.src_len = pos;
            eng.src_mapped_len = 0u;
            eng.src_arena_used = (uint32_t)(((pos + 4095u) & ~UINT64_C(4095)) + 4096u);
            eng.census = &census;
            wf_init_src_frame_0(&eng, "<replaced_values>", pos);
            ok = ok && wf_compile_memory(&eng, false) && census.data_reloc_seen <= BUSTER_WF_DATA_RELOC_LOOKS + 32u * count;
            if (!ok)
            {
                fprintf(stderr, "FAIL: replaced values, %s: %llu looked at for %u (%s)\n", elements[c][1], (unsigned long long)census.data_reloc_seen,
                        count, eng.fail_reason != NULL ? eng.fail_reason : "compiled");
            }
            eng.census = NULL;
            wf_engine_destroy(&eng);
        }
    }
    return ok;
}

// The arrays of wf_test_reloc_index's unit KIND, all of 512 pointers: in .data, but for t in .tdata in the first two kinds.
// Between two units without t in .tdata, nothing but the start of the second takes the first one's relocations back.
static bool wf_test_reloc_index_text(char* dst, uint64_t cap, uint64_t* pos, uint32_t kind)
{
    // First every element by the first text, then every one by the second; %1$u is the element, from the last on in the second.
    static const char* const arrays[4][3] = {
        { "int* v[] = {", "_Thread_local int* t[] = {", "int* w[] = {" },
        { "_Thread_local int* t[] = {", "int* v[] = {", "int* w[] = {" },
        { "int* v[] = {", "int* t[] = {", "int* w[] = {" },
        { "int* t[] = {", "int* v[] = {", "int* w[] = {" },
    };
    bool ok = wf_test_medium_emit(dst, cap, pos, "int x[513], y[512];\n");
    for (uint32_t a = 0u; a < 3u; a += 1u)
    {
        ok = ok && wf_test_medium_emit(dst, cap, pos, "%s\n", arrays[kind][a]);
        for (uint32_t i = 0u; ok && i < 512u; i += 1u)
        {
            // Every sixth has a number first, whose bytes the second text's 0 has to replace.
            const uint32_t e = kind % 2u == 0u ? i : i * 5u % 512u;
            ok = wf_test_medium_emit(dst, cap, pos, (e + 1u) % 6u == 0u ? "[%u] = (int*)0x%x,\n" : "[%u] = &x[%u],\n", e, i + 1u);
        }
        for (uint32_t i = 512u; ok && i > 0u; i -= 1u)
        {
            // Every third loses its address, so that the last relocation takes that one's place.
            ok = i % 3u == 0u ? wf_test_medium_emit(dst, cap, pos, "[%u] = 0,\n", i - 1u) :
                                wf_test_medium_emit(dst, cap, pos, "[%u] = &y[%u],\n", i - 1u, (i + a + kind) % 512u);
        }
        ok = ok && wf_test_medium_emit(dst, cap, pos, "};\n");
    }
    return ok;
}

// #6254: a unit's addresses are the ones that C gives them, whether data_reloc_index finds the ones to replace or a look at
// each does, also when the units before it left entries in the index, and with .data's and .tdata's relocations in turn.
static bool wf_test_reloc_index(void)
{
    static const uint8_t kinds[10] = { 0u, 0u, 1u, 1u, 0u, 1u, 0u, 2u, 3u, 3u };
    static const bool scans[10] = { true, false, false, true, false, false, true, false, false, true };
    bool ok = wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES);
    const bool made = ok;
    for (uint32_t u = 0u; u < 10u && ok; u += 1u)
    {
        WfCensus census;
        memset(&census, 0, sizeof(census));
        census.data_reloc_scan = scans[u];
        if (u != 0u)
        {
            wf_engine_reset_warm(&eng);
        }
        uint64_t pos = 0u;
        ok = wf_test_reloc_index_text((char*)eng.src_arena, BUSTER_WF_VFS_ARENA_BASE - 8192u, &pos, kinds[u]);
        memset(eng.src_arena + pos, 0, BUSTER_WF_SRC_PAD);
        eng.src = eng.src_arena;
        eng.src_len = pos;
        eng.src_mapped_len = 0u;
        eng.src_arena_used = (uint32_t)(((pos + 4095u) & ~UINT64_C(4095)) + 4096u);
        eng.census = &census;
        wf_init_src_frame_0(&eng, "<reloc_index>", pos);
        ok = ok && wf_compile_memory(&eng, false) && (census.data_reloc_indexed != 0u) == !scans[u];
        // Element e of array a has &y[(e + 1 + a + kind) % 512], or 0 when e + 1 is a multiple of 3, which leaves 342.
        uint32_t wrong = 0u;
        for (uint32_t a = 0u; a < 3u && ok; a += 1u)
        {
            const uint32_t t = kinds[u] % 2u == 0u ? 1u : 0u; // the place of t
            const bool tls = a == t && kinds[u] < 2u;
            const WfObjReloc* const relocs = tls ? eng.init_other.relocs : eng.data_relocs;
            const uint32_t count = tls ? eng.init_other.reloc_count : eng.data_reloc_count;
            uint32_t base = UINT32_MAX;
            const char name = a == t ? 't' : (a == 2u ? 'w' : 'v');
            uint32_t y = 0u;
            for (uint32_t s = 1u; s < eng.sym_count; s += 1u)
            {
                const uint32_t id = eng.syms[s].name_off & ~BUSTER_WF_IDENT_SRC_BIT;
                const bool named = (eng.syms[s].name_off & BUSTER_WF_IDENT_SRC_BIT) != 0u && id <= eng.ident_count && eng.ident_str_len[id] == 1u;
                const char c = named ? (char)*wf_ident_ptr(&eng, id) : 0;
                base = c == name ? eng.syms[s].value : base;
                y = c == 'y' ? s : y;
            }
            uint8_t seen[512] = { 0 };
            uint32_t found = 0u;
            for (uint32_t r = 0u; r < count; r += 1u)
            {
                const uint32_t at = relocs[r].offset - base;
                if (at < 4096u)
                {
                    const uint32_t e = at / 8u;
                    const bool right = at % 8u == 0u && seen[e] == 0u && (e + 1u) % 3u != 0u && relocs[r].sym_idx == y &&
                                       relocs[r].addend == (int32_t)(4u * ((e + 1u + a + kinds[u]) % 512u));
                    seen[e] = 1u;
                    found += 1u;
                    wrong += right ? 0u : 1u;
                }
            }
            wrong += found == 342u ? 0u : 1u;
            // The elements without an address are null pointers: their bytes are 0 too.
            for (uint32_t e = 0u; e < 512u && base != UINT32_MAX; e += 1u)
            {
                uint64_t bytes = 0u;
                memcpy(&bytes, (tls ? eng.tdata : eng.data_sec) + base + 8u * e, sizeof(bytes));
                wrong += seen[e] != 0u || bytes == 0u ? 0u : 1u;
            }
        }
        ok = ok && wrong == 0u;
        if (!ok)
        {
            fprintf(stderr, "FAIL: reloc index, unit %u: %u wrong, %llu searches by the index (%s)\n", u, wrong,
                    (unsigned long long)census.data_reloc_indexed, eng.fail_reason != NULL ? eng.fail_reason : "compiled");
        }
        eng.census = NULL;
    }
    if (made)
    {
        wf_engine_destroy(&eng);
    }
    if (ok)
    {
        printf("wf_test_reloc_index: PASS (10 units, 6 of them by the index)\n");
    }
    return ok;
}

// Count the real reader's operations (#6582, #6585). The compiler can reuse its tile and its identifier
// numbers in every one of these units. A label registers a name even in the unit with no jump.
typedef enum
{
    WF_JUMP_TEST_UNUSED,
    WF_JUMP_TEST_EXITS,
    WF_JUMP_TEST_DISTINCT,
    WF_JUMP_TEST_RANGE,
    WF_JUMP_TEST_FORWARD,
    WF_JUMP_TEST_LONG,
    WF_JUMP_TEST_BACK,
    WF_JUMP_TEST_COMPUTED,
    WF_JUMP_TEST_COMMAS,
} WfJumpTest;

static bool wf_test_jump_text(char* dst, uint64_t cap, uint64_t* pos, WfJumpTest test, uint32_t n)
{
    bool ok = wf_test_medium_emit(dst, cap, pos, "int f(int x) {\n");
    const bool lists = test >= WF_JUMP_TEST_FORWARD;
    const bool long_list = test >= WF_JUMP_TEST_LONG;
    const bool distinct = test == WF_JUMP_TEST_DISTINCT || test == WF_JUMP_TEST_RANGE;
    const bool commas = test == WF_JUMP_TEST_COMMAS;
    if (test == WF_JUMP_TEST_RANGE)
    {
        // An outside origin that goes just past these scopes forces a query on a proper subrange.
        ok = ok && wf_test_medium_emit(dst, cap, pos, "if (x == 0) goto out; {\n");
    }
    const uint32_t labels = long_list ? 1u : test == WF_JUMP_TEST_FORWARD ? n / 4u : 0u;
    for (uint32_t i = 0u; i < labels && ok; i += 1u)
    {
        ok = wf_test_medium_emit(dst, cap, pos, "L%u: ;\n", i);
    }
    const uint32_t decls = test == WF_JUMP_TEST_EXITS ? 1u : n;
    for (uint32_t i = 0u; i < decls && ok; i += 1u)
    {
        if (commas)
        {
            ok = wf_test_medium_emit(dst, cap, pos, "%sa%u[8] = {%s}%s\n", i == 0u ? "int " : "", i, i + 1u < n ? "1" : "x", i + 1u < n ? "," : ";");
        }
        else
        {
            ok = wf_test_medium_emit(dst, cap, pos, lists ? "int a%u[8] = {x};\n" : "int a%u[x];\n", i);
        }
    }
    if (long_list)
    {
        ok = ok && *pos + 65537u < cap;
        if (ok)
        {
            memset(dst + *pos, ';', 65537u);
            *pos += 65537u;
        }
        if (test != WF_JUMP_TEST_LONG)
        {
            ok = ok && wf_test_medium_emit(dst, cap, pos, "if (x == 1) goto %s;\n", test == WF_JUMP_TEST_COMPUTED ? "*&&L0" : "L0");
        }
    }
    else if (test != WF_JUMP_TEST_UNUSED)
    {
        for (uint32_t i = 0u; i < n && ok; i += 1u)
        {
            ok = wf_test_medium_emit(dst, cap, pos, "if (x == %u) goto L%u;\n", i, distinct ? i : labels);
        }
    }
    const uint32_t after = test == WF_JUMP_TEST_UNUSED || distinct ? n : long_list ? 0u : 1u;
    for (uint32_t i = 0u; i < after && ok; i += 1u)
    {
        ok = wf_test_medium_emit(dst, cap, pos, "L%u: ;\n", i + labels);
    }
    return ok && wf_test_medium_emit(dst, cap, pos, "%sreturn x; }\n", test == WF_JUMP_TEST_RANGE ? "} out: " : "");
}

static bool wf_test_jump_work(void)
{
    static const struct
    {
        WfJumpTest test;
        uint32_t n;
    } cases[] = {
        { WF_JUMP_TEST_UNUSED, 512u },
        { WF_JUMP_TEST_EXITS, 1024u },
        { WF_JUMP_TEST_EXITS, 4096u },
        { WF_JUMP_TEST_DISTINCT, 128u },
        { WF_JUMP_TEST_DISTINCT, 512u },
        { WF_JUMP_TEST_RANGE, 127u },
        { WF_JUMP_TEST_RANGE, 511u },
        { WF_JUMP_TEST_FORWARD, 1024u },
        // Same label and slot in both units. Only the first body has a jump back to it.
        { WF_JUMP_TEST_BACK, 1u },
        { WF_JUMP_TEST_LONG, 128u },
        { WF_JUMP_TEST_COMPUTED, 1u },
        { WF_JUMP_TEST_COMMAS, 512u },
        { WF_JUMP_TEST_UNUSED, 64u },
    };
    bool ok = wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES);
    const bool made = ok;
    for (uint32_t u = 0u; u < sizeof(cases) / sizeof(cases[0]) && ok; u += 1u)
    {
        WfCensus census;
        memset(&census, 0, sizeof(census));
        if (u != 0u)
        {
            wf_engine_reset_warm(&eng);
        }
        const WfJumpTest test = cases[u].test;
        const uint32_t n = cases[u].n;
        uint64_t pos = 0u;
        ok = wf_test_jump_text((char*)eng.src_arena, BUSTER_WF_VFS_ARENA_BASE - 8192u, &pos, test, n);
        memset(eng.src_arena + pos, 0, BUSTER_WF_SRC_PAD);
        eng.src = eng.src_arena;
        eng.src_len = pos;
        eng.src_mapped_len = 0u;
        eng.src_arena_used = (uint32_t)(((pos + 4095u) & ~UINT64_C(4095)) + 4096u);
        eng.census = &census;
        wf_init_src_frame_0(&eng, "<jump_work>", pos);
        ok = ok && wf_compile_memory(&eng, false);
        const uint64_t copies = test >= WF_JUMP_TEST_BACK ? 1u : 0u;
        const bool extra = test == WF_JUMP_TEST_RANGE || test == WF_JUMP_TEST_COMPUTED;
        const uint64_t origins = test == WF_JUMP_TEST_UNUSED || test == WF_JUMP_TEST_LONG ? 0u : test == WF_JUMP_TEST_COMMAS ? 1u : n + (extra ? 1u : 0u);
        const bool grammar = test == WF_JUMP_TEST_EXITS || test == WF_JUMP_TEST_DISTINCT || test == WF_JUMP_TEST_RANGE;
        // One 64-token walk at most, one grammar walk for VM with jumps, and at most logarithmic queries.
        const uint64_t tokens = eng.stats.total_tokens;
        ok = ok && census.jump_origins == origins && census.jump_windows <= (tokens + 63u) / 64u &&
             (census.jump_grammar != 0u) == grammar && census.jump_grammar <= tokens && census.jump_scope_tokens <= tokens &&
             (census.jump_scope_tokens != 0u) == (test == WF_JUMP_TEST_RANGE) && census.jump_names <= 10u * n &&
             census.jump_steps <= (test == WF_JUMP_TEST_RANGE ? 48u : test == WF_JUMP_TEST_DISTINCT ? 12u : 4u) * n &&
             (test != WF_JUMP_TEST_COMMAS || census.jump_steps == n) && census.jump_lists == (test >= WF_JUMP_TEST_FORWARD ? n : 0u) && census.jump_copies == copies;
        if (!ok)
        {
            fprintf(stderr, "FAIL: jump work unit %u (%s), %llu tokens, %llu windows, %llu origins, %llu names, %llu grammar, %llu scopes, %llu steps, %llu lists, %llu copies\n",
                    u, eng.fail_reason != NULL ? eng.fail_reason : "compiled", (unsigned long long)tokens, (unsigned long long)census.jump_windows,
                    (unsigned long long)census.jump_origins, (unsigned long long)census.jump_names, (unsigned long long)census.jump_grammar,
                    (unsigned long long)census.jump_scope_tokens, (unsigned long long)census.jump_steps, (unsigned long long)census.jump_lists,
                    (unsigned long long)census.jump_copies);
        }
        eng.census = NULL;
        wf_census_release_cold(&census);
    }
    if (made)
    {
        wf_engine_destroy(&eng);
    }
    if (ok)
    {
        printf("wf_test_jump_work: PASS (scope, exit and aggregate work bounds across reused tiles)\n");
    }
    return ok;
}
#endif

// #6008, #6202: compiles count declarations whose types all differ, and one more of the last one's type. The unit has to
// compile and leave as many entries in the table that kind of type has as there are types, or, with a reason, to fail for it.
typedef enum
{
    WF_TEST_DEEP_TYPES,     // six pointers with a qualifier behind more than three, whose types have rows
    WF_TEST_DEEP_PARAMS,    // pointers to functions with a six-pointer parameter
    WF_TEST_FUNCTION_TYPES, // pointers to functions with two three-pointer parameters
    WF_TEST_ENUMS,          // each with a row, its number
    WF_TEST_ATOMIC_POINTERS, // to structs, two struct numbers each: the struct's and the one that stands for it (#5754)
} WfTestTypes;

// The rows of the types that are read in front of and behind six stars, for the count combinations of qualifiers from first
// on: two bits a level, the ones behind the last star's pointee lowest. A qualified type four stars back is too far for a code, what
// points to a type with a row has one, and so has a pointer with a row once it is qualified itself.
static uint32_t wf_test_deep_rows(uint32_t first, uint32_t count)
{
    uint32_t rows = 0u;
    for (uint32_t stars = 4u; stars <= 6u; stars += 1u)
    {
        const uint32_t below = 2u * (6u - stars); // the bits of the levels that come with later stars
        uint32_t last = UINT32_MAX;
        uint32_t last_qualified = UINT32_MAX;
        for (uint32_t n = first; n < first + count; n += 1u)
        {
            const bool has_row = n >> (18u - 2u * stars) != 0u;
            const uint32_t qualified = below != 0u ? n >> (below - 2u) : 0u;
            rows += has_row && n >> below != last ? 1u : 0u;
            rows += has_row && (qualified & 3u) != 0u && qualified != last_qualified ? 1u : 0u;
            last = n >> below;
            last_qualified = qualified;
        }
    }
    return rows;
}

static bool wf_test_qualified_types(WfTestTypes kind, uint32_t count, const char* reason)
{
    static const char* const names[] = { "deep types", "deep parameters", "function types", "enums", "atomic pointers" };
    static const char* const quals[4] = { "", "const ", "volatile ", "const volatile " };
    bool ok = false;
    if (wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
    {
        const uint64_t cap = UINT64_C(1) << 20;
        const uint32_t first = kind == WF_TEST_DEEP_TYPES ? 64u : (kind == WF_TEST_DEEP_PARAMS ? 1u : 0u);
        char* const dst = (char*)eng.src_arena;
        uint64_t pos = 0u;
        // One struct more moves the end of the table from a pair's last pointer to in front of it.
        bool fits = kind != WF_TEST_ATOMIC_POINTERS || reason == NULL || wf_test_medium_emit(dst, cap, &pos, "struct odd;\n");
        for (uint32_t i = 0u; fits && i <= count; i += 1u)
        {
            // Two bits a level, from the first one behind the type on, not all 0 from the fourth on for a deep type.
            const uint32_t type = i + 1u == count ? 0u : (i == count ? count - 1u : i);
            const uint32_t n = type + first;
            const char* q[6];
            for (uint32_t l = 0u; l < 6u; l += 1u)
            {
                q[l] = quals[(n >> (2u * l)) & 3u];
            }
            if (kind == WF_TEST_ENUMS)
            {
                fits = i < count ? wf_test_medium_emit(dst, cap, &pos, "enum e%u { c%u };\n", i, i) : wf_test_medium_emit(dst, cap, &pos, "extern enum e%u t;\n", type);
            }
            else if (kind == WF_TEST_ATOMIC_POINTERS)
            {
                fits = wf_test_medium_emit(dst, cap, &pos, "struct s%u; extern struct s%u* _Atomic t%u;\n", type, type, i);
            }
            else if (kind == WF_TEST_DEEP_PARAMS)
            {
                fits = wf_test_medium_emit(dst, cap, &pos, "extern void (*t%u)(%sint* %s* %s* %s* %s* %s*);\n", i, q[5], q[4], q[3], q[2], q[1], q[0]);
            }
            else if (kind == WF_TEST_FUNCTION_TYPES)
            {
                fits = wf_test_medium_emit(dst, cap, &pos, "extern void (*t%u)(%sint* %s* %s*, %sint* %s* %s*);\n", i, q[2], q[1], q[0],
                                           q[5], q[4], q[3]);
            }
            else
            {
                fits = wf_test_medium_emit(dst, cap, &pos, "extern %sint* %s* %s* %s* %s* %s* t%u;\n", q[5], q[4], q[3], q[2], q[1], q[0], i);
            }
        }
        memset(eng.src_arena + pos, 0, BUSTER_WF_SRC_PAD);
        eng.src = eng.src_arena;
        eng.src_len = pos;
        eng.src_mapped_len = 0u;
        eng.src_arena_used = (uint32_t)(((pos + 4095u) & ~UINT64_C(4095)) + 4096u);
        wf_init_src_frame_0(&eng, "<qualified_types>", pos);
        const bool compiled = wf_compile_memory(&eng, false);
        // The function types' table starts with va_list's.
        const uint32_t entries = kind == WF_TEST_FUNCTION_TYPES ? eng.arr_count - 1u : kind == WF_TEST_ATOMIC_POINTERS ? eng.stand_in_count : eng.type_row_count;
        const uint32_t expected = kind == WF_TEST_DEEP_TYPES || kind == WF_TEST_DEEP_PARAMS ? wf_test_deep_rows(first, count) : count;
        const char* const why = eng.fail_reason != NULL ? eng.fail_reason : "none";
        ok = fits && (reason == NULL ? compiled && entries == expected : !compiled && strstr(why, reason) != NULL);
        ok = ok && eng.structs[0].overlap_flags == 0u; // number 0 stands for no struct, in a full table too
        if (ok)
        {
            printf("wf_test_qualified_types: %u %s, %u entries, %s\n", count, names[kind], entries, compiled ? "compiled" : why);
        }
        else
        {
            fprintf(stderr, "FAIL: wf_test_qualified_types: %u %s: fits=%d compiled=%d entries=%u reason=%s\n", count,
                    names[kind], (int)fits, (int)compiled, entries, why);
        }
        wf_engine_destroy(&eng);
    }
    return ok;
}

// Each table takes its last entry, and one more fails the compile instead of giving a type another one's.
static bool wf_test_qualified_type_tables(void)
{
    return wf_test_qualified_types(WF_TEST_DEEP_TYPES, 4096u - 64u, NULL) &&
           wf_test_qualified_types(WF_TEST_DEEP_PARAMS, 2045u, NULL) &&
           wf_test_qualified_types(WF_TEST_ENUMS, BUSTER_WF_MAX_TYPE_ROWS - 1u, NULL) &&
           wf_test_qualified_types(WF_TEST_ENUMS, BUSTER_WF_MAX_TYPE_ROWS, "more than 16383 enumerated") &&
           wf_test_qualified_types(WF_TEST_ATOMIC_POINTERS, (BUSTER_WF_MAX_STRUCTS - 2u) / 2u, NULL) &&
           wf_test_qualified_types(WF_TEST_ATOMIC_POINTERS, (BUSTER_WF_MAX_STRUCTS - 2u) / 2u, "struct table capacity exceeded") &&
           wf_test_qualified_types(WF_TEST_FUNCTION_TYPES, 2045u, NULL) &&
           wf_test_qualified_types(WF_TEST_FUNCTION_TYPES, 2046u, "function type table capacity exceeded");
}

#if BUSTER_WF_ENABLE_TRACE
#define BUSTER_WF_TEST_NAMES 1024u

// What a unit leaves of its names.
typedef struct WfTestNames WfTestNames;
struct WfTestNames
{
    WfBind binds[BUSTER_WF_TEST_NAMES];
    uint64_t waiting[BUSTER_WF_TEST_NAMES]; // the parameters and the return type a prototype keeps, or 0
    uint32_t syms[BUSTER_WF_TEST_NAMES];
    uint32_t codes[BUSTER_WF_TEST_NAMES]; // ident_ty_extra, and above it what link_log has
    uint32_t count;
    uint32_t inline_defs;
    uint32_t structs;
    uint32_t signatures;
    uint64_t arrays; // what stands behind the array types' numbers
};

static bool wf_test_names_take(const char* first, const char* second, uint32_t tile_target, WfCensus* census, WfTestNames* out)
{
    const size_t a = strlen(first);
    const size_t b = strlen(second);
    wf_engine_reset_warm(&eng);
    eng.census = census;
    eng.tile_target = tile_target;
    memcpy(eng.src_arena, first, a);
    memcpy(eng.src_arena + a, second, b);
    memset(eng.src_arena + a + b, 0, BUSTER_WF_SRC_PAD);
    eng.src = eng.src_arena;
    eng.src_len = a + b;
    eng.src_mapped_len = 0u;
    eng.src_arena_used = (uint32_t)(((a + b + 4095u) & ~(size_t)4095u) + 4096u);
    wf_init_src_frame_0(&eng, "<decl_phrase>", a + b);
    const bool ok = wf_compile_memory(&eng, false) && eng.ident_count < BUSTER_WF_TEST_NAMES;
    memset(out, 0, sizeof(*out));
    out->count = ok ? eng.ident_count + 1u : 0u;
    out->inline_defs = eng.inl_def_count;
    out->structs = eng.struct_count;
    out->signatures = eng.fn_sig_count;
    for (uint32_t i = 1u; i <= eng.arr_count; i += 1u)
    {
        out->arrays = (out->arrays * 1099511628211u + eng.arr_info[i].elem_type) * 1099511628211u + eng.arr_info[i].elem_count + 1u;
    }
    for (uint32_t id = 1u; id < out->count; id += 1u)
    {
        const uint32_t proto = eng.fn_proto_idx[id];
        out->binds[id] = eng.binds[id];
        out->codes[id] = eng.ident_ty_extra[id] | (wf_ident_link(&eng, id) & ~BUSTER_WF_LINK_LOG_ID_MASK);
        out->syms[id] = eng.ident_sym_idx[id];
        if (proto != 0u)
        {
            const WfLazyProto kept = eng.lazy_protos[proto];
            const bool in_tile = (kept.tok_off & BUSTER_WF_LAZY_IN_TILE_BIT) != 0u;
            const uint32_t raw_off = kept.tok_off & BUSTER_WF_LAZY_OFF_MASK;
            const uint8_t* const tk = in_tile ? eng.main_tile->kind_buf0 + raw_off : eng.lazy_tok_k + raw_off;
            const uint32_t* const td = in_tile ? eng.main_tile->data_buf0 + raw_off : eng.lazy_tok_d + raw_off;
            uint64_t sum = ((uint64_t)kept.ret_type << 32) | (kept.tok_len + 1u);
            for (uint32_t i = 0u; i < kept.tok_len; i += 1u)
            {
                const uint8_t kind = tk[i];
                const bool valued = kind >= WF_TOK_IDENT && kind <= WF_TOK_SPELL;
                sum = sum * 1099511628211u + kind + (valued ? (uint64_t)td[i] << 8 : 0u);
            }
            out->waiting[id] = sum;
        }
    }
    eng.census = NULL;
    return ok;
}

// #5928: a declaration read by its phrase has to leave its name as wf_lower_tile does. The trace census sends every one
// there, so each text is compiled both ways and what is left of every name compared. One engine compiles them all: the
// phrases it remembers outlive a text, and the same typedefs stand for other types in the next one. The small tiles cut
// the declarations at every token.
static bool wf_test_decl_phrase_parity(void)
{
    static const char* const types[] = {
        "typedef int ta; typedef const char* tb; struct s { int a; };\n",
        "typedef unsigned char ta; typedef struct s* tb;\n",
        "typedef const long long ta; typedef signed char* const tb; struct s { ta a; tb b; };\n",
        "typedef volatile short ta; typedef int tb[3]; struct s;\n",
        "typedef struct s { long a[3]; } ta; typedef ta* tb;\n",
        "typedef _Bool ta; typedef double tb; union s;\n",
        "typedef int ta(int); typedef int (*tb)(void); struct s;\n",
    };
    static const char decls[] =
        "extern ta* o1; extern const ta* o2; extern ta* const o3; extern const ta* const volatile o4; extern volatile ta* o5;\n"
        "extern ta const* const* o6; extern ta** const* volatile o7; extern tb* o8; extern const tb* const o9;\n"
        "extern signed char p1; extern const long long p2; extern int const volatile p3; extern unsigned long long int* p4;\n"
        "extern char const* const p5[]; extern const signed char p6[3]; extern int unsigned p7[]; extern long signed const* p8;\n"
        "extern __attribute__((visibility(\"hidden\"))) const int* q1; extern int q2 __attribute__((unused)); extern int q3, *q4;\n"
        "__attribute__((visibility(\"protected\"))) extern volatile int q5; extern __attribute__((aligned(16))) int q6;\n"
        "extern struct s* q7; extern const struct s* const q8; extern struct later* q9;\n"
        "extern int* restrict s1; extern const int* restrict const volatile s2; extern int* const restrict* restrict* s3[2];\n"
        "extern const char* restrict* s4; int* restrict* s5(char* restrict); typedef int* restrict s6; extern s6* s7;\n"
        "ta* f1(ta* a, tb* b); extern const ta* f2(const char*, int) __attribute__((nothrow)) __attribute__((nonnull(1)));\n"
        "const int* const f3(void); extern unsigned char(f4)(int); volatile int* f5(void); struct s* f6(struct s*);\n"
        "__attribute__((visibility(\"hidden\"))) int f7(int (*)(int), int[3]); extern int f8(int) __asm__(\"other\");\n"
        "static __attribute__((always_inline, visibility(\"hidden\"))) int f9(int); int f10(const char*, ...); double f11(void);\n"
        "typedef ta* d1; typedef const ta* const d2; typedef volatile int d3; typedef signed char d4; typedef const d4 d5;\n"
        "typedef unsigned long long int d6; __extension__ typedef long long d7; typedef d5* const d8; typedef int d9, *d10;\n"
        "extern d5 r1; extern d8 r2; d5 r3(d6); extern d8* const r4; d3* r5(void);\n"
        "static inline int g1(int a) { return a; } static __inline__ __attribute__((unused)) const int* g2(int* a) { return a; }\n"
        "static __inline__ d6 __attribute__((always_inline, nodebug)) g3(d6 a, d4 b) { return a + b; }\n"
        "static __inline__ d6 __attribute__((always_inline, nodebug)) g3b(d6 a, d4 b) { return a - b; }\n"
        "static __inline__ ta* __attribute__((always_inline, nodebug, target(\"sse2\"))) g3c(ta* a) { return a; }\n"
        "static __inline__ ta* __attribute__((always_inline, nodebug, target(\"sse2\"))) g3d(ta* a, int b) { return a; }\n"
        "static inline int g4(void) { return 1; } static inline int g4b(void) { return 2; } static inline double g4c(void) { return 1.0; }\n"
        "static inline int g5(int a, int b, int c, int d, int e, int f, int g) { return a + g; }\n"
        "static inline struct s* g6(struct s* a) { return a; } static inline struct s* g6b(struct s* a) { return a; }\n"
        "static inline int g7(int); static inline int g8(int a) { return a; }\n"
        "int f12(int a, int b, int c, int d, int e, int f, int g); typedef d6 d11; typedef d4 d12;\n"
        "int f1_again(int); int f1_again(int a) { return a; } int f1_again(int);\n";
    static const uint32_t targets[] = { 0u, 16u, 37u, 80u };
    static WfTestNames ordinary;
    static WfTestNames by_phrase;
    bool ok = false;
    if (wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
    {
        uint32_t names = 0u;
        uint32_t phrases = 0u;
        ok = true;
        for (uint32_t t = 0u; ok && t < sizeof(targets) / sizeof(targets[0]); t += 1u)
        {
            for (uint32_t u = 0u; ok && u < sizeof(types) / sizeof(types[0]); u += 1u)
            {
                WfCensus census;
                memset(&census, 0, sizeof(census));
                ok = wf_test_names_take(types[u], decls, targets[t], &census, &ordinary) &&
                     wf_test_names_take(types[u], decls, targets[t], NULL, &by_phrase);
                wf_census_release_cold(&census);
                if (!ok)
                {
                    fprintf(stderr, "FAIL: wf_test_decl_phrase_parity: text %u, tile target %u: %s\n", u, targets[t],
                            eng.fail_reason != NULL ? eng.fail_reason : "too many names");
                }
                else
                {
                    ok = memcmp(&ordinary, &by_phrase, sizeof(ordinary)) == 0;
                    for (uint32_t id = 1u; !ok && id < ordinary.count; id += 1u)
                    {
                        if (ordinary.binds[id] != by_phrase.binds[id] || ordinary.codes[id] != by_phrase.codes[id] ||
                            ordinary.syms[id] != by_phrase.syms[id] || ordinary.waiting[id] != by_phrase.waiting[id])
                        {
                            fprintf(stderr,
                                    "FAIL: wf_test_decl_phrase_parity: text %u, tile target %u, %.*s: binding %llx and %llx, codes %x and %x, "
                                    "symbol %u and %u, parameters %llx and %llx\n",
                                    u, targets[t], (int)eng.ident_str_len[id], (const char*)wf_ident_ptr(&eng, id),
                                    (unsigned long long)ordinary.binds[id], (unsigned long long)by_phrase.binds[id], ordinary.codes[id],
                                    by_phrase.codes[id], ordinary.syms[id], by_phrase.syms[id], (unsigned long long)ordinary.waiting[id],
                                    (unsigned long long)by_phrase.waiting[id]);
                        }
                    }
                    if (!ok)
                    {
                        fprintf(stderr,
                                "FAIL: wf_test_decl_phrase_parity: text %u, tile target %u: inline functions %u and %u, structs %u and %u, "
                                "signatures %u and %u, arrays %llx and %llx\n",
                                u, targets[t], ordinary.inline_defs, by_phrase.inline_defs, ordinary.structs, by_phrase.structs, ordinary.signatures,
                                by_phrase.signatures, (unsigned long long)ordinary.arrays, (unsigned long long)by_phrase.arrays);
                    }
                    names += ordinary.count;
                }
            }
        }
        for (uint32_t i = 0u; i < BUSTER_WF_PHRASE_MEMOS; i += 1u)
        {
            phrases += eng.phrase_memos[i].use != WF_PHRASE_OTHER ? 1u : 0u;
        }
        // Without a remembered phrase the ordinary path was compared with itself.
        if (ok && phrases < 40u)
        {
            fprintf(stderr, "FAIL: wf_test_decl_phrase_parity: only %u phrases were read\n", phrases);
            ok = false;
        }
        if (ok)
        {
            printf("wf_test_decl_phrase_parity: PASS (%zu texts at %zu tile targets, %u names, %u phrases)\n", sizeof(types) / sizeof(types[0]),
                   sizeof(targets) / sizeof(targets[0]), names, phrases);
        }
        wf_engine_destroy(&eng);
    }
    return ok;
}
#endif

// #5928: what an attribute list does is remembered by its names' numbers, which a warm reset outside a batch gives anew.
// The second unit's `weak` then has the number of the first unit's unknown attribute.
static bool wf_test_attr_memo_renumbered(void)
{
    static const char* const units[2] = {
        "int f(int) __attribute__((none)); int g(void) { return f(1); }\n",
        "int f(int) __attribute__((weak)); int g(void) { return f(1); }\n",
    };
    bool ok = false;
    if (wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_UNITY))
    {
        uint32_t ids[2] = { 0u, 0u };
        uint8_t binds[2] = { 0u, 0u };
        bool compiled = true;
        for (uint32_t u = 0u; u < 2u && compiled; u += 1u)
        {
            const uint64_t len = strlen(units[u]);
            if (u != 0u)
            {
                wf_engine_reset_warm(&eng);
            }
            memcpy(eng.src_arena, units[u], len);
            memset(eng.src_arena + len, 0, BUSTER_WF_SRC_PAD);
            eng.src = eng.src_arena;
            eng.src_len = len;
            eng.src_mapped_len = 0u;
            eng.src_arena_used = 8192u;
            wf_init_src_frame_0(&eng, "<attr_memo>", len);
            compiled = wf_compile_memory(&eng, false);
            for (uint32_t i = 1u; compiled && i < eng.sym_count; i += 1u)
            {
                const uint32_t id = eng.syms[i].name_off & ~BUSTER_WF_IDENT_SRC_BIT;
                if ((eng.syms[i].name_off & BUSTER_WF_IDENT_SRC_BIT) != 0u && eng.ident_str_len[id] == 1u && wf_ident_ptr(&eng, id)[0] == 'f')
                {
                    ids[u] = id;
                    binds[u] = eng.syms[i].bind;
                }
            }
        }
        ok = compiled && ids[0] != 0u && ids[0] == ids[1] && binds[0] == STB_GLOBAL && binds[1] == STB_WEAK;
        if (ok)
        {
            printf("wf_test_attr_memo_renumbered: f is number %u in both units, global in the first and weak in the second\n", ids[0]);
        }
        else
        {
            fprintf(stderr, "FAIL: attribute lists across a warm reset (compiled=%d ids=%u,%u binds=%u,%u)\n",
                    (int)compiled, ids[0], ids[1], binds[0], binds[1]);
        }
        wf_engine_destroy(&eng);
    }
    return ok;
}

// Check the byte scan before the nesting checks reject wrapped input. All opens in one block
// reach the biased total of 128. Mixed tokens move different counts across the eight-byte groups.
static bool wf_test_depth_scan(void)
{
    bool ok = true;
    for (uint32_t start = 0u; ok && start < 256u; ++start)
    {
        uint8_t b = (uint8_t)start;
        uint8_t p = (uint8_t)(255u - start);
        __m128i running = _mm_unpacklo_epi64(_mm_set1_epi8((char)b), _mm_set1_epi8((char)p));
        for (uint32_t block = 0u; ok && block < 6u; ++block)
        {
            uint64_t mask[5] = {0};
            uint8_t want_b[64];
            uint8_t want_p[64];
            for (uint32_t i = 0u; i < 64u; ++i)
            {
                const uint32_t k = block < 4u ? block : (start + block + i + i / 8u) % 5u;
                mask[k] |= UINT64_C(1) << i;
                b = (uint8_t)(b + (k == 0u) - (k == 1u));
                p = (uint8_t)(p + (k == 2u) - (k == 3u));
                want_b[i] = b;
                want_p[i] = p;
            }
            const WfDepths d = wf_scan_depths(running, mask[0], mask[1], mask[2], mask[3]);
            running = d.next;
            ok = memcmp(&d.braces, want_b, 64u) == 0 && memcmp(&d.parens, want_p, 64u) == 0 &&
                 (uint8_t)_mm_extract_epi8(running, 0) == b && (uint8_t)_mm_extract_epi8(running, 8) == p;
            if (!ok)
            {
                fprintf(stderr, "FAIL: depth scan at start %u block %u\n", start, block);
            }
        }
    }
    return ok;
}

#if BUSTER_WF_ENABLE_TRACE
// #5959: a recording is the recorder's structures as they stand, so its version changes with them. Writes one and reads it
// back as a program outside the compiler would: the header, the size the counts add up to, and each symbol's type code
// at their byte offset, as numbers, so that neither a structure nor a bit's meaning moves without this test.
static bool wf_test_record_format(void)
{
    static const char unit[] = "extern volatile int* a; const char* const* const b = 0; signed char c; long long* d; int e; int* restrict f; const volatile int* restrict***** g;\n";
    // One name a letter, in the order above. The last one's type has the third of three rows: four stars, five and six.
    static const uint32_t expected[7] = { 0x0002u, 0x0070u, 0x0100u, 0x0100u, 0x0000u, 0x0200u, 0x4003u };
    static WfRecorder rec;
    char path[] = "/tmp/wf-record-XXXXXX";
    bool ok = false;
    const int fd = mkstemp(path);
    if (fd >= 0 && wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
    {
        const uint64_t len = sizeof(unit) - 1u;
        memset(&rec, 0, sizeof(rec));
        eng.rec = &rec;
        memcpy(eng.src_arena, unit, len);
        memset(eng.src_arena + len, 0, BUSTER_WF_SRC_PAD);
        eng.src = eng.src_arena;
        eng.src_len = len;
        eng.src_mapped_len = 0u;
        eng.src_arena_used = 8192u;
        wf_init_src_frame_0(&eng, "<record>", len);
        static uint8_t file[65536];
        const bool written = wf_compile_memory(&eng, false) && wf_rec_write_file_cold(&rec, path);
        const ssize_t got = written ? read(fd, file, sizeof(file)) : 0;
        uint32_t head[13] = { 0u };
        memcpy(head, file, sizeof(head));
        const uint64_t size = sizeof(head) + (uint64_t)head[3] * sizeof(WfRecFunc) + (uint64_t)head[4] * 32u + (uint64_t)head[5] * sizeof(WfRecStruct) +
                              (uint64_t)head[6] * sizeof(WfRecField) + (uint64_t)head[7] * 8u + (uint64_t)head[8] * 16u + (uint64_t)head[9] * 8u +
                              (uint64_t)head[10] * 8u + (uint64_t)head[12] * sizeof(WfRecType);
        ok = got > 0 && head[0] == UINT32_C(0x31524657) && head[1] == 4u && head[2] == 1u && head[3] == 0u && head[12] == 3u && (uint64_t)got == size;
        for (uint32_t i = 0u; ok && i < head[12]; i += 1u)
        {
            WfRecType type;
            memcpy(&type, file + size - (uint64_t)(head[12] - i) * sizeof(type), sizeof(type));
            // Under four stars `const volatile` is three levels behind and `restrict` two, which a code still holds.
            ok = type.unit_id == 0u && type.number == i + 1u && type.row.kind == WF_ROW_POINTER && type.row.of_code == (i == 0u ? 0x0888u : 0x4000u + i);
        }
        uint32_t seen = 0u;
        for (uint32_t i = 0u; ok && i < head[4]; i += 1u)
        {
            const uint8_t* const sym = file + sizeof(head) + (size_t)i * 32u;
            uint32_t id = 0u;
            uint32_t code = 0u;
            memcpy(&id, sym + 4u, sizeof(id));
            memcpy(&code, sym + 28u, sizeof(code));
            const uint32_t letter = id <= eng.ident_count && eng.ident_str_len[id] == 1u ? (uint32_t)wf_ident_ptr(&eng, id)[0] - 'a' : 7u;
            if (letter < 7u)
            {
                seen |= 1u << letter;
                ok = code == expected[letter];
            }
        }
        ok = ok && seen == 0x7fu;
        if (ok)
        {
            printf("wf_test_record_format: version 4, %u symbols, seven names' types and %u rows\n", head[4], head[12]);
        }
        else
        {
            fprintf(stderr, "FAIL: wf_test_record_format: written=%d bytes=%lld of %llu magic=%x version=%u names=%x\n", (int)written, (long long)got,
                    (unsigned long long)size, head[0], head[1], seen);
        }
        eng.rec = NULL;
        wf_rec_destroy_cold(&rec);
        wf_engine_destroy(&eng);
    }
    if (fd >= 0)
    {
        close(fd);
        unlink(path);
    }
    return ok;
}
#endif

// C edition / strictness / trigraph isolation across units in one reused WfEngine (#6740):
// exercises VFS, hdr_pool, predef_snap, and pre_pool (including deferred_warm_reset and post-reset CLI changes).
static bool wf_test_c_std_isolation(void)
{
    bool ok = false;
    char dir[] = "/tmp/wf_c_std_iso_XXXXXX";
    if (mkdtemp(dir) != NULL)
    {
        char hdr_path[PATH_MAX];
        char unit_path[PATH_MAX];
        char inc_flag[PATH_MAX];
        snprintf(hdr_path, sizeof(hdr_path), "%s/shared.h", dir);
        snprintf(unit_path, sizeof(unit_path), "%s/unit.c", dir);
        snprintf(inc_flag, sizeof(inc_flag), "-I%s", dir);
        static const char hdr_src[] =
            "static const char wf_iso_hdr[] = \"\?\?=\";\n"
            "#ifdef __STDC_VERSION__\n"
            "#if __STDC_VERSION__ == 199409L\n"
            "#define WF_ISO_VER 1\n"
            "#elif __STDC_VERSION__ == 199901L\n"
            "#define WF_ISO_VER 2\n"
            "#elif __STDC_VERSION__ == 201112L\n"
            "#define WF_ISO_VER 3\n"
            "#elif __STDC_VERSION__ == 201710L\n"
            "#define WF_ISO_VER 4\n"
            "#elif __STDC_VERSION__ == 202311L\n"
            "#define WF_ISO_VER 5\n"
            "#else\n"
            "#define WF_ISO_VER 6\n"
            "#endif\n"
            "#else\n"
            "#define WF_ISO_VER 0\n"
            "#endif\n"
            "#ifdef __STRICT_ANSI__\n"
            "#define WF_ISO_STRICT 1\n"
            "#else\n"
            "#define WF_ISO_STRICT 0\n"
            "#endif\n"
            "#ifdef linux\n"
            "#define WF_ISO_LINUX 1\n"
            "#else\n"
            "#define WF_ISO_LINUX 0\n"
            "#endif\n";
        static const char unit_src[] =
            "#include \"shared.h\"\n"
            "static const char wf_iso_main[] = \"\?\?=\";\n"
            "#ifdef __STRICT_ANSI__\n"
            "static int wf_iso_kw(void) { int asm = 1; return asm; }\n"
            "#else\n"
            "static int wf_iso_kw(void) { typeof(1) x = 1; asm(\"\" : \"+r\"(x)); return x; }\n"
            "#endif\n"
            "enum {\n"
            "    WF_ISO_CODE = WF_ISO_VER * 100000 + WF_ISO_STRICT * 10000 + WF_ISO_LINUX * 1000 +\n"
            "                  __STDC_HOSTED__ * 100 + (int)sizeof(wf_iso_hdr) * 10 +\n"
            "                  (int)sizeof(wf_iso_main) + (int)sizeof(CLI_TRI) * 1000000\n"
            "};\n"
            "int wf_iso_fn(void) { return WF_ISO_CODE + wf_iso_kw(); }\n";
        FILE* const hf = fopen(hdr_path, "wb");
        FILE* const uf = fopen(unit_path, "wb");
        const bool wrote = hf != NULL && uf != NULL &&
                           fwrite(hdr_src, 1u, sizeof(hdr_src) - 1u, hf) == sizeof(hdr_src) - 1u &&
                           fwrite(unit_src, 1u, sizeof(unit_src) - 1u, uf) == sizeof(unit_src) - 1u;
        if (hf != NULL)
        {
            fclose(hf);
        }
        if (uf != NULL)
        {
            fclose(uf);
        }
        if (wrote && wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_BATCH))
        {
            typedef struct WfIsoStep WfIsoStep;
            struct WfIsoStep
            {
                const char* flag0;
                const char* flag1;
                bool reset_before_apply;
                bool pooled;
                int want;
            };
            // Code = def_len*1e6 + ver*1e5 + strict*1e4 + linux*1e3 + hosted*100 + hdr_len*10 + main_len.
            // Trigraphs ON -> sizeof("??=") == 2 (2000022); OFF -> sizeof("??=") == 4 (4000044).
            static const WfIsoStep steps[] = {
                { "-std=c17", NULL, false, true, 2410122 },
                { "-std=c17", NULL, false, true, 2410122 },
                { "-std=c23", NULL, false, true, 4510144 },
                { "-std=c90", NULL, true, false, 2010122 },
                { "-std=gnu90", NULL, false, true, 4001144 },
                { "-std=iso9899:199409", NULL, true, false, 2110122 },
                { "-std=gnu17", NULL, false, true, 4401144 },
                { "-std=c23", "-ffreestanding", false, false, 4510044 },
                { "-std=c23", "-fhosted", true, false, 4510144 },
                { "-ansi", "-D__STDC_VERSION__=123", false, true, 2610122 },
            };
            eng.batch_mode = true;
            ok = true;
            for (uint32_t s = 0u; ok && s < (uint32_t)(sizeof(steps) / sizeof(steps[0])); s += 1u)
            {
                if (s != 0u && steps[s].reset_before_apply)
                {
                    wf_engine_reset_warm(&eng);
                }
                WfCli cli;
                memset(&cli, 0, sizeof(cli));
                cli.tool = "buster-wf";
                char* av[8];
                int ac = 0;
                av[ac++] = "buster-wf";
                av[ac++] = "-c";
                av[ac++] = inc_flag;
                av[ac++] = "-DCLI_TRI=\"\?\?=\"";
                if (steps[s].flag0 != NULL)
                {
                    av[ac++] = (char*)steps[s].flag0;
                }
                if (steps[s].flag1 != NULL)
                {
                    av[ac++] = (char*)steps[s].flag1;
                }
                av[ac++] = unit_path;
                for (int ai = 1; ai < ac; ai += 1)
                {
                    wf_cli_take(&cli, ac, av, &ai);
                }
                if (!wf_cli_check(&cli))
                {
                    fprintf(stderr, "FAIL: wf_test_c_std_isolation step %u cli errors=%u\n", s, cli.error_count);
                    ok = false;
                }
                else
                {
                    wf_cli_apply(&cli, &eng);
                    if (s != 0u && !steps[s].reset_before_apply)
                    {
                        if (steps[s].pooled && wf_pre_pool_active(&eng))
                        {
                            eng.deferred_warm_reset = true;
                        }
                        else
                        {
                            wf_engine_reset_warm(&eng);
                        }
                    }
                    const bool built = steps[s].pooled
                                           ? wf_compile_unit_pooled(&eng, unit_path, false)
                                           : (wf_read_source_into_slab(&eng, unit_path) && wf_compile_memory(&eng, false));
                    int got = -1;
                    if (built)
                    {
                        for (uint32_t id = 1u; id <= eng.ident_count; id += 1u)
                        {
                            if (eng.ident_str_len[id] == 11u && memcmp(wf_ident_ptr(&eng, id), "WF_ISO_CODE", 11u) == 0)
                            {
                                got = (int)wf_val_disp(eng.binds[id]);
                                break;
                            }
                        }
                    }
                    if (!built || got != steps[s].want)
                    {
                        fprintf(stderr, "FAIL: wf_test_c_std_isolation step %u (%s %s): built=%d got=%d want=%d reason=%s\n",
                                s, steps[s].flag0 != NULL ? steps[s].flag0 : "",
                                steps[s].flag1 != NULL ? steps[s].flag1 : "",
                                (int)built, got, steps[s].want,
                                eng.fail_reason != NULL ? eng.fail_reason : "(none)");
                        ok = false;
                    }
                }
            }
            if (ok)
            {
                printf("wf_test_c_std_isolation: PASS (%u cross-mode cache isolation steps)\n",
                       (unsigned)(sizeof(steps) / sizeof(steps[0])));
            }
            wf_engine_destroy(&eng);
        }
        (void)unlink(hdr_path);
        (void)unlink(unit_path);
        (void)rmdir(dir);
    }
    return ok;
}

// Cache soundness when callers mutate -D / -U string buffers in place at identical pointer addresses (#6740 review):
// verifies preamble pool (wf_compile_unit_pooled + deferred_warm_reset), post-reset predef_snap invalidation,
// lazy macro bodies, hosted/freestanding flips, and zero-CLI-define fast-path edition/strictness switches.
static bool wf_test_predef_reuse_same_ptr(void)
{
    bool ok = false;
    char dir[] = "/tmp/wf_predef_ptr_XXXXXX";
    if (mkdtemp(dir) != NULL)
    {
        char hdr_path[PATH_MAX];
        char unit_path[PATH_MAX];
        snprintf(hdr_path, sizeof(hdr_path), "%s/shared.h", dir);
        snprintf(unit_path, sizeof(unit_path), "%s/unit.c", dir);
        static const char hdr_src[] =
            "enum { WF_P_HDR_TRI_SZ = (int)sizeof(\"\?\?=\") };\n"
            "#ifdef WF_MUT_VAL\n"
            "#if WF_MUT_VAL == 1\n"
            "#define WF_P_HDR_BRANCH 1\n"
            "#elif WF_MUT_VAL == 2\n"
            "#define WF_P_HDR_BRANCH 2\n"
            "#elif WF_MUT_VAL == 7\n"
            "#define WF_P_HDR_BRANCH 3\n"
            "#else\n"
            "#define WF_P_HDR_BRANCH 4\n"
            "#endif\n"
            "#else\n"
            "#define WF_P_HDR_BRANCH 0\n"
            "#endif\n"
            "#ifdef __STDC_HOSTED__\n"
            "#define WF_P_HOSTED __STDC_HOSTED__\n"
            "#else\n"
            "#define WF_P_HOSTED 9\n"
            "#endif\n"
            "#ifdef __STRICT_ANSI__\n"
            "#define WF_P_STRICT 1\n"
            "#else\n"
            "#define WF_P_STRICT 0\n"
            "#endif\n"
            "#ifdef __STDC_VERSION__\n"
            "#if __STDC_VERSION__ == 202311L\n"
            "#define WF_P_VER 2\n"
            "#else\n"
            "#define WF_P_VER 1\n"
            "#endif\n"
            "#else\n"
            "#define WF_P_VER 0\n"
            "#endif\n";
        static const char unit_src[] =
            "#include \"shared.h\"\n"
            "#ifdef WF_MUT_VAL\n"
            "#define WF_P_VAL WF_MUT_VAL\n"
            "#else\n"
            "#define WF_P_VAL 0\n"
            "#endif\n"
            "enum {\n"
            "    WF_P_CODE = WF_P_VER * 1000000 + WF_P_STRICT * 100000 + WF_P_HOSTED * 10000 +\n"
            "                WF_P_HDR_TRI_SZ * 1000 + WF_P_HDR_BRANCH * 100 + WF_P_VAL\n"
            "};\n"
            "int wf_p_fn(void) { return WF_P_CODE; }\n";
        FILE* const hf = fopen(hdr_path, "wb");
        FILE* const uf = fopen(unit_path, "wb");
        const bool wrote = hf != NULL && uf != NULL &&
                           fwrite(hdr_src, 1u, sizeof(hdr_src) - 1u, hf) == sizeof(hdr_src) - 1u &&
                           fwrite(unit_src, 1u, sizeof(unit_src) - 1u, uf) == sizeof(unit_src) - 1u;
        if (hf != NULL)
        {
            fclose(hf);
        }
        if (uf != NULL)
        {
            fclose(uf);
        }
        if (wrote && wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_BATCH))
        {
            // Fixed storage addresses reused across every translation: only the bytes inside change.
            char def_buf[64];
            char undef_buf[64];
            eng.batch_mode = true;
            eng.inc_dirs[0] = dir;
            eng.inc_dir_count = 1u;
            eng.cli_defines[0] = def_buf;
            eng.cli_undefs[0] = undef_buf;

            typedef struct WfPtrStep WfPtrStep;
            struct WfPtrStep
            {
                const char* label;
                uint8_t c_std;
                bool strict;
                const char* def_text;   // NULL => cli_define_count = 0
                const char* undef_text; // NULL => cli_undef_count = 0
                bool pooled;
                bool reset_before_mutate;
                bool check_pool_hit;
                int want;
            };
            // Code = ver*1e6 + strict*1e5 + hosted*1e4 + hdr_tri*1e3 + hdr_branch*100 + val.
            static const WfPtrStep steps[] = {
                // 1) Warm up the preamble pool with def_buf="WF_MUT_VAL=1", undef_buf="WF_NOOP_AAA".
                { "pool_seed_1", WF_C_STD_17, true, "WF_MUT_VAL=1", "WF_NOOP_AAA", true, false, false, 1112101 },
                { "pool_capture_1", WF_C_STD_17, true, "WF_MUT_VAL=1", "WF_NOOP_AAA", true, false, false, 1112101 },
                { "pool_hit_1", WF_C_STD_17, true, "WF_MUT_VAL=1", "WF_NOOP_AAA", true, false, true, 1112101 },
                // Mutate ONLY 1 char in def_buf at the identical pointer address while preamble pool is hot.
                { "pool_def_mut", WF_C_STD_17, true, "WF_MUT_VAL=2", "WF_NOOP_AAA", true, false, false, 1112202 },
                // Re-warm preamble pool with WF_MUT_VAL=2, then mutate undef_buf in place to undef WF_MUT_VAL.
                { "pool_capture_2", WF_C_STD_17, true, "WF_MUT_VAL=2", "WF_NOOP_AAA", true, false, false, 1112202 },
                { "pool_hit_2", WF_C_STD_17, true, "WF_MUT_VAL=2", "WF_NOOP_AAA", true, false, true, 1112202 },
                { "pool_undef_mut", WF_C_STD_17, true, "WF_MUT_VAL=2", "WF_MUT_VAL", true, false, false, 1112000 },
                // Re-warm preamble pool again, then switch edition C17 -> C23 while pool is hot.
                { "pool_capture_3", WF_C_STD_17, true, "WF_MUT_VAL=2", "WF_MUT_VAL", true, false, false, 1112000 },
                { "pool_hit_3", WF_C_STD_17, true, "WF_MUT_VAL=2", "WF_MUT_VAL", true, false, true, 1112000 },
                { "pool_c23_switch", WF_C_STD_23, true, "WF_MUT_VAL=2", "WF_MUT_VAL", true, false, false, 2114000 },
                // 2) Post-wf_engine_reset_warm in-place mutations (predef_snap restored BEFORE bytes change).
                { "snap_seed", WF_C_STD_17, true, "WF_MUT_VAL=1", "WF_NOOP_AAA", false, false, false, 1112101 },
                { "snap_post_reset_def", WF_C_STD_17, true, "WF_MUT_VAL=2", "WF_NOOP_AAA", false, true, false, 1112202 },
                { "snap_post_reset_lazy", WF_C_STD_17, true, "WF_MUT_VAL=3+4", "WF_NOOP_AAA", false, true, false, 1112307 },
                { "snap_post_reset_undef", WF_C_STD_17, true, "WF_MUT_VAL=3+4", "WF_MUT_VAL", false, true, false, 1112000 },
                // Hosted/freestanding flips via identical pointer storage.
                { "hosted_0_seed", WF_C_STD_23, true, "__STDC_HOSTED__=0", "WF_NOOP_AAA", false, false, false, 2104000 },
                { "hosted_1_same_ptr", WF_C_STD_23, true, "__STDC_HOSTED__=1", "WF_NOOP_AAA", false, true, false, 2114000 },
                { "hosted_undef_same_ptr", WF_C_STD_23, true, "__STDC_HOSTED__=1", "__STDC_HOSTED__", false, true, false, 2194000 },
                // 3) Zero-CLI-define/undefine fast path across edition and strictness switches.
                { "zero_cli_c17", WF_C_STD_17, true, NULL, NULL, false, false, false, 1112000 },
                { "zero_cli_c23", WF_C_STD_23, true, NULL, NULL, false, true, false, 2114000 },
                { "zero_cli_c90", WF_C_STD_90, true, NULL, NULL, false, true, false, 112000 },
                { "zero_cli_gnu17", WF_C_STD_17, false, NULL, NULL, false, true, false, 1014000 },
            };
            ok = true;
            uint32_t prev_captured = 0u;
            uint32_t prev_restored = 0u;
            uint32_t prev_sticky = 0u;
            for (uint32_t s = 0u; ok && s < (uint32_t)(sizeof(steps) / sizeof(steps[0])); s += 1u)
            {
                const WfPtrStep* const st = &steps[s];
                if (s != 0u && st->reset_before_mutate)
                {
                    wf_engine_reset_warm(&eng);
                    if (!eng.pp_predefs_seeded || eng.predef_snap == NULL || !eng.predef_snap->valid)
                    {
                        fprintf(stderr, "FAIL: wf_test_predef_reuse_same_ptr step %s expected restored predef_snap before mutation\n", st->label);
                        ok = false;
                    }
                }
                if (ok)
                {
                    eng.pp_c_std = st->c_std;
                    eng.pp_strict_ansi = st->strict;
                    if (st->def_text != NULL)
                    {
                        snprintf(def_buf, sizeof(def_buf), "%s", st->def_text);
                        eng.cli_define_count = 1u;
                    }
                    else
                    {
                        eng.cli_define_count = 0u;
                    }
                    if (st->undef_text != NULL)
                    {
                        snprintf(undef_buf, sizeof(undef_buf), "%s", st->undef_text);
                        eng.cli_undef_count = 1u;
                    }
                    else
                    {
                        eng.cli_undef_count = 0u;
                    }
                    // Verify pointer addresses stay strictly identical whenever -D / -U are active.
                    if ((eng.cli_define_count != 0u && eng.cli_defines[0] != def_buf) ||
                        (eng.cli_undef_count != 0u && eng.cli_undefs[0] != undef_buf))
                    {
                        fprintf(stderr, "FAIL: wf_test_predef_reuse_same_ptr step %s pointer changed\n", st->label);
                        ok = false;
                    }
                }
                if (ok)
                {
                    if (s != 0u && !st->reset_before_mutate)
                    {
                        if (st->pooled && wf_pre_pool_active(&eng))
                        {
                            eng.deferred_warm_reset = true;
                        }
                        else
                        {
                            wf_engine_reset_warm(&eng);
                        }
                    }
                    const bool built = st->pooled
                                           ? wf_compile_unit_pooled(&eng, unit_path, false)
                                           : (wf_read_source_into_slab(&eng, unit_path) && wf_compile_memory(&eng, false));
                    int got = -1;
                    if (built)
                    {
                        for (uint32_t id = 1u; id <= eng.ident_count; id += 1u)
                        {
                            if (eng.ident_str_len[id] == 9u && memcmp(wf_ident_ptr(&eng, id), "WF_P_CODE", 9u) == 0)
                            {
                                got = (int)wf_val_disp(eng.binds[id]);
                                break;
                            }
                        }
                    }
                    if (!built || got != st->want)
                    {
                        fprintf(stderr, "FAIL: wf_test_predef_reuse_same_ptr step %u (%s): built=%d got=%d want=%d reason=%s\n",
                                s, st->label, (int)built, got, st->want,
                                eng.fail_reason != NULL ? eng.fail_reason : "(none)");
                        ok = false;
                    }
                    else if (st->check_pool_hit)
                    {
                        const uint32_t cur_captured = eng.pre_pool != NULL ? eng.pre_pool->captured : 0u;
                        const uint32_t cur_restored = eng.pre_pool != NULL ? eng.pre_pool->restored : 0u;
                        const uint32_t cur_sticky = eng.pre_pool != NULL ? eng.pre_pool->sticky_hits : 0u;
                        if (eng.pre_pool == NULL || cur_captured <= prev_captured || cur_restored <= prev_restored ||
                            cur_sticky <= prev_sticky)
                        {
                            fprintf(stderr, "FAIL: wf_test_predef_reuse_same_ptr step %s expected sticky preamble hit (captured=%u/%u restored=%u/%u sticky=%u/%u)\n",
                                    st->label, cur_captured, prev_captured, cur_restored, prev_restored, cur_sticky, prev_sticky);
                            ok = false;
                        }
                        prev_captured = cur_captured;
                        prev_restored = cur_restored;
                        prev_sticky = cur_sticky;
                    }
                }
            }
            if (ok)
            {
                printf("wf_test_predef_reuse_same_ptr: PASS (%u in-place -D/-U and zero-CLI cache steps)\n",
                       (unsigned)(sizeof(steps) / sizeof(steps[0])));
            }
            wf_engine_destroy(&eng);
        }
        (void)unlink(hdr_path);
        (void)unlink(unit_path);
        (void)rmdir(dir);
    }
    return ok;
}

static bool wf_write_test_bytes(const char* path, const char* data, size_t len)
{
    bool ok = false;
    FILE* const fp = fopen(path, "wb");
    if (fp != NULL)
    {
        ok = (len == 0u || fwrite(data, 1u, len, fp) == len) && fclose(fp) == 0;
    }
    return ok;
}

// C23/GNU23 __has_embed operator, status macros, parameter validation, search order, skipped groups and batch isolation (#6867).
static bool wf_test_c23_has_embed(void)
{
    bool ok = false;
    char dir[] = "/tmp/wf_c23_embed_XXXXXX";
    if (mkdtemp(dir) == NULL)
    {
        fprintf(stderr, "FAIL: wf_test_c23_has_embed mkdtemp failed\n");
    }
    else
    {
        char p_data[320];
        char p_empty[320];
        char p_skip[320];
        char p_adir[320];
        char p_qdir[320];
        char p_qfile[320];
        char p_qadir[320];
        char p_idir[320];
        char p_ifile[320];
        char p_afile[320];
        char p_bfile[320];
        char p_sdir[320];
        char p_sfile[320];
        char p_afdir[320];
        char p_affile[320];
        char p_sub[320];
        char p_subbin[320];
        char p_subhdr[320];
        char p_unit[320];
        char p_iso[320];
        char p_d1[320];
        char p_d2[320];
        char p_d3[320];
        char p_u1[320];
        char p_u2[320];
        char p_u3[320];
        char p_l1[320];
        char p_l2[320];
        char p_shdr[320];
        char p_dhdr[320];
        char p_dbin[320];
        char p_du[320];
        snprintf(p_data, sizeof(p_data), "%s/data.bin", dir);
        snprintf(p_empty, sizeof(p_empty), "%s/empty.bin", dir);
        snprintf(p_skip, sizeof(p_skip), "%s/skipped.bin", dir);
        snprintf(p_adir, sizeof(p_adir), "%s/adir", dir);
        snprintf(p_qdir, sizeof(p_qdir), "%s/qdir", dir);
        snprintf(p_qfile, sizeof(p_qfile), "%s/qdir/q.bin", dir);
        snprintf(p_qadir, sizeof(p_qadir), "%s/qdir/adir", dir);
        snprintf(p_idir, sizeof(p_idir), "%s/idir", dir);
        snprintf(p_ifile, sizeof(p_ifile), "%s/idir/i.bin", dir);
        snprintf(p_afile, sizeof(p_afile), "%s/idir/a.bin", dir);
        snprintf(p_bfile, sizeof(p_bfile), "%s/idir/b.bin", dir);
        snprintf(p_sdir, sizeof(p_sdir), "%s/sdir", dir);
        snprintf(p_sfile, sizeof(p_sfile), "%s/sdir/s.bin", dir);
        snprintf(p_afdir, sizeof(p_afdir), "%s/afterdir", dir);
        snprintf(p_affile, sizeof(p_affile), "%s/afterdir/af.bin", dir);
        snprintf(p_sub, sizeof(p_sub), "%s/sub", dir);
        snprintf(p_subbin, sizeof(p_subbin), "%s/sub/sub.bin", dir);
        snprintf(p_subhdr, sizeof(p_subhdr), "%s/sub/hdr.h", dir);
        snprintf(p_unit, sizeof(p_unit), "%s/unit.c", dir);
        snprintf(p_iso, sizeof(p_iso), "%s/iso", dir);
        snprintf(p_d1, sizeof(p_d1), "%s/iso/d1", dir);
        snprintf(p_d2, sizeof(p_d2), "%s/iso/d2", dir);
        snprintf(p_d3, sizeof(p_d3), "%s/iso/d3", dir);
        snprintf(p_u1, sizeof(p_u1), "%s/iso/d1/u.c", dir);
        snprintf(p_u2, sizeof(p_u2), "%s/iso/d2/u.c", dir);
        snprintf(p_u3, sizeof(p_u3), "%s/iso/d3/u.c", dir);
        snprintf(p_l1, sizeof(p_l1), "%s/iso/d1/local.bin", dir);
        snprintf(p_l2, sizeof(p_l2), "%s/iso/d2/local.bin", dir);
        snprintf(p_shdr, sizeof(p_shdr), "%s/iso/shared.h", dir);
        snprintf(p_dhdr, sizeof(p_dhdr), "%s/iso/dyn.h", dir);
        snprintf(p_dbin, sizeof(p_dbin), "%s/iso/dyn.bin", dir);
        snprintf(p_du, sizeof(p_du), "%s/iso/du.c", dir);

        const bool dirs_ok = mkdir(p_adir, 0755) == 0 && mkdir(p_qdir, 0755) == 0 && mkdir(p_idir, 0755) == 0 &&
                             mkdir(p_sdir, 0755) == 0 && mkdir(p_afdir, 0755) == 0 && mkdir(p_sub, 0755) == 0 &&
                             mkdir(p_iso, 0755) == 0 && mkdir(p_d1, 0755) == 0 && mkdir(p_d2, 0755) == 0 &&
                             mkdir(p_d3, 0755) == 0;
        const bool files_ok = dirs_ok &&
                              wf_write_test_bytes(p_data, "ABCD", 4u) &&
                              wf_write_test_bytes(p_empty, "", 0u) &&
                              wf_write_test_bytes(p_skip, "SKIP", 4u) &&
                              wf_write_test_bytes(p_qfile, "QQ", 2u) &&
                              wf_write_test_bytes(p_qadir, "FROM_QDIR", 9u) &&
                              wf_write_test_bytes(p_ifile, "II", 2u) &&
                              wf_write_test_bytes(p_afile, "AA", 2u) &&
                              wf_write_test_bytes(p_bfile, "BB", 2u) &&
                              wf_write_test_bytes(p_sfile, "SS", 2u) &&
                              wf_write_test_bytes(p_affile, "AF", 2u) &&
                              wf_write_test_bytes(p_subbin, "SUB", 3u) &&
                              wf_write_test_bytes(p_l1, "ABCD", 4u) &&
                              wf_write_test_bytes(p_l2, "", 0u);
        static const char sub_hdr_src[] =
            "#if __has_embed(\"sub.bin\") != __STDC_EMBED_FOUND__\n"
            "#error sub.bin not found from header\n"
            "#endif\n"
            "#if __has_embed(\"data.bin\") != __STDC_EMBED_NOT_FOUND__\n"
            "#error data.bin should not resolve from sub/hdr.h\n"
            "#endif\n"
            "#if __has_embed(<sub.bin>) != __STDC_EMBED_NOT_FOUND__\n"
            "#error angled sub.bin should not search header dir\n"
            "#endif\n";
        static const char iso_hdr_src[] =
            "#ifndef ISO_SHARED_H\n"
            "#define ISO_SHARED_H\n"
            "#define ISO_QUERY __has_embed(\"local.bin\")\n"
            "#endif\n";
        static const char iso_unit_src[] =
            "#include \"shared.h\"\n"
            "#if ISO_QUERY == 1\n"
            "enum { WF_EMB_ISO = 1 };\n"
            "#elif ISO_QUERY == 2\n"
            "enum { WF_EMB_ISO = 2 };\n"
            "#else\n"
            "enum { WF_EMB_ISO = 0 };\n"
            "#endif\n"
            "int get(void) { return WF_EMB_ISO; }\n";
        static const char dyn_hdr_src[] =
            "#ifndef ISO_DYN_H\n"
            "#define ISO_DYN_H\n"
            "#if __has_embed(\"dyn.bin\") == 1\n"
            "#define ISO_DYN_VAL 1\n"
            "#elif __has_embed(\"dyn.bin\") == 2\n"
            "#define ISO_DYN_VAL 2\n"
            "#else\n"
            "#define ISO_DYN_VAL 0\n"
            "#endif\n"
            "#endif\n";
        static const char dyn_unit_src[] =
            "#include \"dyn.h\"\n"
            "enum { WF_EMB_DYN = ISO_DYN_VAL };\n"
            "int get(void) { return WF_EMB_DYN; }\n";
        const bool hdrs_ok = files_ok &&
                             wf_write_test_bytes(p_subhdr, sub_hdr_src, sizeof(sub_hdr_src) - 1u) &&
                             wf_write_test_bytes(p_shdr, iso_hdr_src, sizeof(iso_hdr_src) - 1u) &&
                             wf_write_test_bytes(p_dhdr, dyn_hdr_src, sizeof(dyn_hdr_src) - 1u) &&
                             wf_write_test_bytes(p_du, dyn_unit_src, sizeof(dyn_unit_src) - 1u) &&
                             wf_write_test_bytes(p_u1, iso_unit_src, sizeof(iso_unit_src) - 1u) &&
                             wf_write_test_bytes(p_u2, iso_unit_src, sizeof(iso_unit_src) - 1u) &&
                             wf_write_test_bytes(p_u3, iso_unit_src, sizeof(iso_unit_src) - 1u);
        if (!hdrs_ok)
        {
            fprintf(stderr, "FAIL: wf_test_c23_has_embed fixture setup failed\n");
        }
        else if (wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_BATCH))
        {
            char pos_src[8192];
            snprintf(pos_src, sizeof(pos_src),
                     "#include \"sub/hdr.h\"\n"
                     "#ifndef __has_embed\n"
                     "#error missing __has_embed\n"
                     "#elif !defined(__has_embed) || !defined __has_embed\n"
                     "#error defined(__has_embed) false\n"
                     "#elif !defined(__STDC_EMBED_NOT_FOUND__) || !defined(__STDC_EMBED_FOUND__) || !defined(__STDC_EMBED_EMPTY__)\n"
                     "#error missing embed status macros\n"
                     "#elif __STDC_EMBED_NOT_FOUND__ != 0 || __STDC_EMBED_FOUND__ != 1 || __STDC_EMBED_EMPTY__ != 2\n"
                     "#error wrong embed status macro values\n"
                     "#elif __has_embed(\"data.bin\") != 1\n"
                     "#error data.bin != 1\n"
                     "#elif __has_embed(\"empty.bin\") != 2\n"
                     "#error empty.bin != 2\n"
                     "#elif __has_embed(\"__buster_missing_6739.bin\") != 0\n"
                     "#error missing != 0\n"
                     "#elif __has_embed(\"data.bin\" limit(0)) != 2\n"
                     "#error limit(0) on data.bin != 2\n"
                     "#elif __has_embed(\"empty.bin\" limit(0)) != 2\n"
                     "#error limit(0) on empty.bin != 2\n"
                     "#elif __has_embed(\"__buster_missing_6739.bin\" limit(0)) != 0\n"
                     "#error limit(0) on missing != 0\n"
                     "#elif __has_embed(\"data.bin\" limit(1)) != 1 || __has_embed(\"data.bin\" limit(4)) != 1 || __has_embed(\"data.bin\" limit(100)) != 1\n"
                     "#error positive limit on data.bin != 1\n"
                     "#elif __has_embed(\"data.bin\" limit(18446744073709551615ULL)) != 1 || __has_embed(\"data.bin\" limit(-1U)) != 1 || __has_embed(\"data.bin\" limit(1U - 2U)) != 1\n"
                     "#error unsigned large limit != 1\n"
                     "#elif __has_embed(\"data.bin\" __limit__(0)) != 2\n"
                     "#error __limit__(0) != 2\n"
                     "#elif __has_embed(\"data.bin\" limit(2 + 2 - 4)) != 2 || __has_embed(\"data.bin\" limit(UNDEF_LIM)) != 2 || __has_embed(\"data.bin\" limit('a' - 'a')) != 2\n"
                     "#error computed zero limit != 2\n"
                     "#elif __has_embed(\"data.bin\" limit(0 && 1 / 0)) != 2 || __has_embed(\"data.bin\" limit(1 ? 0 : 9)) != 2\n"
                     "#error short-circuit/ternary limit != 2\n"
                     "#elif __has_embed(\"data.bin\" limit(__has_embed(\"empty.bin\") - 2)) != 2\n"
                     "#error nested __has_embed in limit != 2\n"
                     "#elif __has_embed(\"data.bin\" limit(__has_include(\"data.bin\") - 1)) != 2\n"
                     "#error nested __has_include in limit != 2\n"
                     "#elif __has_embed(\"data.bin\" prefix() suffix() if_empty()) != 1\n"
                     "#error empty standard params != 1\n"
                     "#elif __has_embed(\"data.bin\" suffix(,9) if_empty(42) prefix(7,) limit(2)) != 1\n"
                     "#error out-of-order params != 1\n"
                     "#elif __has_embed(\"data.bin\" __prefix__([1]{2}(3)) __suffix__(,9) __if_empty__(42)) != 1\n"
                     "#error dunder standard params != 1\n"
                     "#elif __has_embed(\"data.bin\" prefix(defined(X))) != 1\n"
                     "#error prefix(defined(X)) != 1\n"
                     "#elif __has_embed(\"empty.bin\" prefix(1,) suffix(,2) if_empty(42)) != 2\n"
                     "#error empty with params != 2\n"
                     "#elif __has_embed(\"data.bin\" limit(0) prefix(1,) if_empty(42)) != 2\n"
                     "#error limit(0) with params != 2\n"
                     "#elif __has_embed(\"data.bin\" bogus) != 0 || __has_embed(\"data.bin\" bogus(1, (2), \"x\")) != 0\n"
                     "#error unsupported bare param != 0\n"
                     "#elif __has_embed(\"data.bin\" vendor::param) != 0 || __has_embed(\"data.bin\" vendor::param(a::b, 1 + 2)) != 0\n"
                     "#error unsupported prefixed param != 0\n"
                     "#elif __has_embed(\"data.bin\" limit(0) bogus) != 0 || __has_embed(\"empty.bin\" vendor::param) != 0 || __has_embed(\"__buster_missing_6739.bin\" bogus bogus) != 0\n"
                     "#error unsupported param precedence != 0\n"
                     "#elif __has_embed(<data.bin>) != 0 || __has_embed(\"q.bin\") != 1 || __has_embed(<q.bin>) != 0\n"
                     "#error quote/angle search mismatch\n"
                     "#elif __has_embed(\"i.bin\") != 1 || __has_embed(<i.bin>) != 1 || __has_embed(\"s.bin\") != 1 || __has_embed(<s.bin>) != 1 || __has_embed(\"af.bin\") != 1 || __has_embed(<af.bin>) != 1\n"
                     "#error inc search path mismatch\n"
                     "#elif __has_embed(\"adir\") != 1\n"
                     "#error directory entry not skipped\n"
                     "#elif __has_embed(\"%s\") != 1 || __has_embed(<%s>) != 1\n"
                     "#error absolute resource path != 1\n"
                     "#elif __has_embed(< a.bin >) != 0\n"
                     "#error spaces in angled name ignored\n"
                     "#endif\n"
                     "#define F_DATA \"data.bin\"\n"
                     "#define F_ANG <i.bin>\n"
                     "#define L_ZERO limit(0)\n"
                     "#define BOTH_E \"data.bin\" limit(0)\n"
                     "#define STR_E(x) #x\n"
                     "#define Q_OBJ __has_embed(\"data.bin\" limit(0))\n"
                     "#define Q_FN(x) __has_embed(x)\n"
                     "#define Q_NAME __has_embed\n"
                     "#define P_NAME limit\n"
                     "#define P_VAL 0\n"
                     "#define X_REC X_REC + 1\n"
                     "#define Q_ONCE __has_embed(\"data.bin\" limit(X_REC - 1))\n"
                     "#define RP )\n"
                     "#define a b\n"
                     "#if __has_embed(<a.bin>) != 1\n"
                     "#error direct angled expanded macro\n"
                     "#elif __has_embed(F_DATA) != 1 || __has_embed(F_ANG) != 1 || __has_embed(F_DATA L_ZERO) != 2 || __has_embed(BOTH_E) != 2\n"
                     "#error operand macro expansion failed\n"
                     "#elif __has_embed(STR_E(data.bin)) != 1 || __has_embed(\"data.bin\" P_NAME(P_VAL)) != 2\n"
                     "#error stringize/param macro failed\n"
                     "#elif Q_OBJ != 2 || Q_FN(\"data.bin\") != 1 || Q_NAME(\"empty.bin\") != 2 || Q_ONCE != 2\n"
                     "#error replacement-list macro expansion failed\n"
                     "#elif __has_embed(\"data.bin\" RP != 1\n"
                     "#error closing paren macro failed\n"
                     "#endif\n"
                     "#define limit bogus\n"
                     "#if __has_embed(\"data.bin\" limit(0)) != 0\n"
                     "#error macro-overridden limit != 0\n"
                     "#endif\n"
                     "#undef limit\n"
                     "#define prefix limit\n"
                     "#if __has_embed(\"data.bin\" prefix(0)) != 2\n"
                     "#error macro-overridden prefix->limit != 2\n"
                     "#endif\n"
                     "#undef prefix\n"
                     "#if 0 && __has_embed(\"data.bin\")\n"
                     "#error dead and took branch\n"
                     "#elif !(1 || __has_embed(\"data.bin\"))\n"
                     "#error dead or failed\n"
                     "#endif\n"
                     "#if 0\n"
                     "#if __has_embed(\"skipped.bin\") || __has_embed() || __has_embed(\"data.bin\" limit(-1))\n"
                     "#endif\n"
                     "#endif\n"
                     "#if 1\n"
                     "enum { WF_EMB_OK = __STDC_EMBED_NOT_FOUND__ * 100 + __STDC_EMBED_FOUND__ * 10 + __STDC_EMBED_EMPTY__ };\n"
                     "#elif __has_embed(\"skipped.bin\" limit(-1))\n"
                     "#error skipped elif evaluated\n"
                     "#endif\n"
                     "int main(void) { return WF_EMB_OK == 12 ? 0 : 1; }\n",
                     p_data, p_data);

            static const char early_src[] =
                "#ifdef __has_embed\n"
                "#error __has_embed defined in earlier dialect\n"
                "#endif\n"
                "#if defined(__has_embed) || defined(__STDC_EMBED_NOT_FOUND__) || defined(__STDC_EMBED_FOUND__) || defined(__STDC_EMBED_EMPTY__)\n"
                "#error embed macros defined in earlier dialect\n"
                "#endif\n"
                "#if defined(__has_embed) && __has_embed(\"data.bin\")\n"
                "#error guarded __has_embed true in earlier dialect\n"
                "#endif\n"
                "enum { WF_EMB_OK = 77 };\n"
                "int main(void) { return 0; }\n";

            eng.batch_mode = true;
            ok = true;

            static const char* const c23_stds[] = { "-std=c23", "-std=gnu23", "-std=c2x", "-std=gnu2x", "-std=iso9899:2024" };
            static const char* const early_stds[] = { NULL, "-ansi", "-std=c90", "-std=gnu90", "-std=iso9899:199409", "-std=c99", "-std=gnu99", "-std=c11", "-std=gnu11", "-std=c17", "-std=gnu17" };
            for (uint32_t m = 0u; ok && m < (uint32_t)(sizeof(c23_stds) / sizeof(c23_stds[0])); m += 1u)
            {
                if (!wf_write_test_bytes(p_unit, pos_src, strlen(pos_src)))
                {
                    ok = false;
                }
                else
                {
                    WfCli cli;
                    memset(&cli, 0, sizeof(cli));
                    cli.tool = "buster-wf";
                    char* av[16];
                    int ac = 0;
                    av[ac++] = "buster-wf";
                    av[ac++] = "-c";
                    av[ac++] = (char*)c23_stds[m];
                    av[ac++] = "-pedantic-errors";
                    av[ac++] = "-iquote";
                    av[ac++] = p_qdir;
                    av[ac++] = "-I";
                    av[ac++] = p_idir;
                    av[ac++] = "-isystem";
                    av[ac++] = p_sdir;
                    av[ac++] = "-idirafter";
                    av[ac++] = p_afdir;
                    av[ac++] = p_unit;
                    for (int ai = 1; ai < ac; ai += 1)
                    {
                        wf_cli_take(&cli, ac, av, &ai);
                    }
                    wf_cli_apply(&cli, &eng);
                    if (m != 0u)
                    {
                        wf_engine_reset_warm(&eng);
                    }
                    const bool built = wf_cli_check(&cli) && wf_read_source_into_slab(&eng, p_unit) && wf_compile_memory(&eng, false);
                    int got = -1;
                    if (built)
                    {
                        for (uint32_t id = 1u; id <= eng.ident_count; id += 1u)
                        {
                            if (eng.ident_str_len[id] == 9u && memcmp(wf_ident_ptr(&eng, id), "WF_EMB_OK", 9u) == 0)
                            {
                                got = (int)wf_val_disp(eng.binds[id]);
                                break;
                            }
                        }
                    }
                    if (!built || got != 12)
                    {
                        fprintf(stderr, "FAIL: wf_test_c23_has_embed positive %s built=%d got=%d reason=%s\n",
                                c23_stds[m], (int)built, got, eng.fail_reason != NULL ? eng.fail_reason : "(none)");
                        ok = false;
                    }
                }
            }

            for (uint32_t m = 0u; ok && m < (uint32_t)(sizeof(early_stds) / sizeof(early_stds[0])); m += 1u)
            {
                if (!wf_write_test_bytes(p_unit, early_src, sizeof(early_src) - 1u))
                {
                    ok = false;
                }
                else
                {
                    WfCli cli;
                    memset(&cli, 0, sizeof(cli));
                    cli.tool = "buster-wf";
                    char* av[8];
                    int ac = 0;
                    av[ac++] = "buster-wf";
                    av[ac++] = "-c";
                    if (early_stds[m] != NULL)
                    {
                        av[ac++] = (char*)early_stds[m];
                    }
                    av[ac++] = p_unit;
                    for (int ai = 1; ai < ac; ai += 1)
                    {
                        wf_cli_take(&cli, ac, av, &ai);
                    }
                    wf_cli_apply(&cli, &eng);
                    wf_engine_reset_warm(&eng);
                    const bool built = wf_cli_check(&cli) && wf_read_source_into_slab(&eng, p_unit) && wf_compile_memory(&eng, false);
                    int got = -1;
                    if (built)
                    {
                        for (uint32_t id = 1u; id <= eng.ident_count; id += 1u)
                        {
                            if (eng.ident_str_len[id] == 9u && memcmp(wf_ident_ptr(&eng, id), "WF_EMB_OK", 9u) == 0)
                            {
                                got = (int)wf_val_disp(eng.binds[id]);
                                break;
                            }
                        }
                    }
                    if (!built || got != 77)
                    {
                        fprintf(stderr, "FAIL: wf_test_c23_has_embed early %s built=%d got=%d reason=%s\n",
                                early_stds[m] != NULL ? early_stds[m] : "(default)", (int)built, got,
                                eng.fail_reason != NULL ? eng.fail_reason : "(none)");
                        ok = false;
                    }
                }
            }

            static const char* const neg_cases[] = {
                "#if __has_embed\n#endif\n",
                "#if __has_embed()\n#endif\n",
                "#if __has_embed(\"\")\n#endif\n",
                "#if __has_embed(<>)\n#endif\n",
                "#if __has_embed(L\"data.bin\")\n#endif\n",
                "#if __has_embed(\"data.bin\"\n#endif\n",
                "#if __has_embed(\"data.bin)\n#endif\n",
                "#if __has_embed(<data.bin)\n#endif\n",
                "#if __has_embed(\"data.bin\", limit(1))\n#endif\n",
                "#if __has_embed(\"data.bin\" 123)\n#endif\n",
                "#if __has_embed(\"data.bin\" ::foo)\n#endif\n",
                "#if __has_embed(\"data.bin\" foo::)\n#endif\n",
                "#if __has_embed(\"data.bin\" foo:bar)\n#endif\n",
                "#if __has_embed(\"data.bin\" foo : : bar)\n#endif\n",
                "#if __has_embed(\"data.bin\" a::b::c)\n#endif\n",
                "#if __has_embed(\"data.bin\" limit)\n#endif\n",
                "#if __has_embed(\"data.bin\" prefix)\n#endif\n",
                "#if __has_embed(\"data.bin\" limit())\n#endif\n",
                "#if __has_embed(\"data.bin\" limit(-1))\n#endif\n",
                "#if __has_embed(\"data.bin\" limit(1 - 2))\n#endif\n",
                "#if __has_embed(\"data.bin\" limit(-9223372036854775807LL - 1))\n#endif\n",
                "#if __has_embed(\"data.bin\" limit(1 / 0))\n#endif\n",
                "#define X 1\n#if __has_embed(\"data.bin\" limit(defined(X)))\n#endif\n",
                "#if __has_embed(\"data.bin\" limit(1, 0))\n#endif\n",
                "#if __has_embed(\"data.bin\" limit((1, 0)))\n#endif\n",
                "#if __has_embed(\"data.bin\" limit(1.5))\n#endif\n",
                "#if __has_embed(\"data.bin\" limit(\"x\"))\n#endif\n",
                "#if __has_embed(\"data.bin\" limit(1) limit(2))\n#endif\n",
                "#if __has_embed(\"data.bin\" limit(1) __limit__(2))\n#endif\n",
                "#if __has_embed(\"data.bin\" prefix(1) __prefix__(2))\n#endif\n",
                "#if __has_embed(\"data.bin\" suffix(1) suffix(2))\n#endif\n",
                "#if __has_embed(\"data.bin\" if_empty(1) if_empty(2))\n#endif\n",
                "#if __has_embed(\"data.bin\" bogus limit(-1))\n#endif\n",
                "#if __has_embed(\"__buster_missing_6739.bin\" limit(1) limit(2))\n#endif\n",
                "#if __has_embed(\"data.bin\" prefix({))\n#endif\n",
                "#if __has_embed(\"data.bin\" prefix([))\n#endif\n",
                "#if 0 && __has_embed()\n#endif\n",
                "#if 0 && __has_embed(\"data.bin\" limit(-1))\n#endif\n",
                "#if 0 && __has_embed(UNDEF_NAME)\n#endif\n",
                "#define W(x) __has_embed(x)\n#if 0 && W(UNDEF_NAME)\n#endif\n",
                "int v = __has_embed(\"data.bin\");\n",
            };
            for (uint32_t ni = 0u; ok && ni < (uint32_t)(sizeof(neg_cases) / sizeof(neg_cases[0])); ni += 1u)
            {
                if (!wf_write_test_bytes(p_unit, neg_cases[ni], strlen(neg_cases[ni])))
                {
                    ok = false;
                }
                else
                {
                    WfCli cli;
                    memset(&cli, 0, sizeof(cli));
                    cli.tool = "buster-wf";
                    char* av[5];
                    int ac = 0;
                    av[ac++] = "buster-wf";
                    av[ac++] = "-c";
                    av[ac++] = "-std=c23";
                    av[ac++] = p_unit;
                    for (int ai = 1; ai < ac; ai += 1)
                    {
                        wf_cli_take(&cli, ac, av, &ai);
                    }
                    wf_cli_apply(&cli, &eng);
                    wf_engine_reset_warm(&eng);
                    const bool built = wf_read_source_into_slab(&eng, p_unit) && wf_compile_memory(&eng, false);
                    if (built || eng.fail_reason == NULL)
                    {
                        fprintf(stderr, "FAIL: wf_test_c23_has_embed neg[%u] unexpectedly compiled: %s\n", ni, neg_cases[ni]);
                        ok = false;
                    }
                }
            }

            // Multi-unit pooled batch isolation: identical units in 3 directories with different local.bin states.
            if (ok)
            {
                WfCli cli;
                memset(&cli, 0, sizeof(cli));
                cli.tool = "buster-wf";
                char* av[8];
                int ac = 0;
                av[ac++] = "buster-wf";
                av[ac++] = "-c";
                av[ac++] = "-std=c23";
                av[ac++] = "-I";
                av[ac++] = p_iso;
                av[ac++] = p_u1;
                av[ac++] = p_u2;
                av[ac++] = p_u3;
                for (int ai = 1; ai < ac; ai += 1)
                {
                    wf_cli_take(&cli, ac, av, &ai);
                }
                wf_cli_apply(&cli, &eng);
                const char* const units[3] = { p_u1, p_u2, p_u3 };
                const int wants[3] = { 1, 2, 0 };
                for (uint32_t ui = 0u; ok && ui < 3u; ui += 1u)
                {
                    wf_engine_reset_warm(&eng);
                    const bool built = wf_compile_unit_pooled(&eng, units[ui], false);
                    int got = -1;
                    if (built)
                    {
                        for (uint32_t id = 1u; id <= eng.ident_count; id += 1u)
                        {
                            if (eng.ident_str_len[id] == 10u && memcmp(wf_ident_ptr(&eng, id), "WF_EMB_ISO", 10u) == 0)
                            {
                                got = (int)wf_val_disp(eng.binds[id]);
                                break;
                            }
                        }
                    }
                    if (!built || got != wants[ui])
                    {
                        fprintf(stderr, "FAIL: wf_test_c23_has_embed batch unit %u built=%d got=%d want=%d reason=%s\n",
                                ui, (int)built, got, wants[ui], eng.fail_reason != NULL ? eng.fail_reason : "(none)");
                        ok = false;
                    }
                }
                // Header directly evaluating __has_embed must not be replayed or preamble-cached across resource changes.
                for (uint32_t di = 0u; ok && di < 3u; di += 1u)
                {
                    bool prep = false;
                    if (di == 0u)
                    {
                        prep = wf_write_test_bytes(p_dbin, "ABCD", 4u);
                    }
                    else if (di == 1u)
                    {
                        prep = wf_write_test_bytes(p_dbin, "", 0u);
                    }
                    else
                    {
                        prep = unlink(p_dbin) == 0;
                    }
                    wf_engine_reset_warm(&eng);
                    const bool built = prep && wf_compile_unit_pooled(&eng, p_du, false);
                    int got = -1;
                    if (built)
                    {
                        for (uint32_t id = 1u; id <= eng.ident_count; id += 1u)
                        {
                            if (eng.ident_str_len[id] == 10u && memcmp(wf_ident_ptr(&eng, id), "WF_EMB_DYN", 10u) == 0)
                            {
                                got = (int)wf_val_disp(eng.binds[id]);
                                break;
                            }
                        }
                    }
                    if (!built || got != wants[di])
                    {
                        fprintf(stderr, "FAIL: wf_test_c23_has_embed dyn hdr step %u built=%d got=%d want=%d reason=%s\n",
                                di, (int)built, got, wants[di], eng.fail_reason != NULL ? eng.fail_reason : "(none)");
                        ok = false;
                    }
                }
            }

            if (ok)
            {
                printf("wf_test_c23_has_embed: PASS (5 C23/GNU23 modes, 11 early modes, 41 negative cases, 6 pooled batch/header steps)\n");
            }
            wf_engine_destroy(&eng);
        }

        (void)unlink(p_data);
        (void)unlink(p_empty);
        (void)unlink(p_skip);
        (void)unlink(p_qfile);
        (void)unlink(p_qadir);
        (void)unlink(p_ifile);
        (void)unlink(p_afile);
        (void)unlink(p_bfile);
        (void)unlink(p_sfile);
        (void)unlink(p_affile);
        (void)unlink(p_subbin);
        (void)unlink(p_subhdr);
        (void)unlink(p_unit);
        (void)unlink(p_u1);
        (void)unlink(p_u2);
        (void)unlink(p_u3);
        (void)unlink(p_l1);
        (void)unlink(p_l2);
        (void)unlink(p_shdr);
        (void)unlink(p_dhdr);
        (void)unlink(p_dbin);
        (void)unlink(p_du);
        (void)rmdir(p_adir);
        (void)rmdir(p_qdir);
        (void)rmdir(p_idir);
        (void)rmdir(p_sdir);
        (void)rmdir(p_afdir);
        (void)rmdir(p_sub);
        (void)rmdir(p_d1);
        (void)rmdir(p_d2);
        (void)rmdir(p_d3);
        (void)rmdir(p_iso);
        (void)rmdir(dir);
    }
    return ok;
}

// C23/GNU23 #embed directive: emitted token sequences in initializers and non-initializer expressions, macro
// expansion, combined standard/dunder parameters, empty/limit(0)/streaming (>16 KiB) resources, normal search paths,
// diagnostics, early-dialect separation, inactive groups, tile targets, and pooled batch/header isolation (#6868).
static bool wf_test_c23_embed(void)
{
    bool ok = false;
    char dir[] = "/tmp/wf_c23_embed_dir_XXXXXX";
    if (mkdtemp(dir) == NULL)
    {
        fprintf(stderr, "FAIL: wf_test_c23_embed mkdtemp failed\n");
    }
    else
    {
        char p_data[320];
        char p_empty[320];
        char p_all256[320];
        char p_stream[320];
        char p_adir[320];
        char p_qdir[320];
        char p_qfile[320];
        char p_qadir[320];
        char p_idir[320];
        char p_ifile[320];
        char p_sdir[320];
        char p_sfile[320];
        char p_afdir[320];
        char p_affile[320];
        char p_sub[320];
        char p_subbin[320];
        char p_subhdr[320];
        char p_unit[320];
        char p_iso[320];
        char p_d1[320];
        char p_d2[320];
        char p_d3[320];
        char p_u1[320];
        char p_u2[320];
        char p_u3[320];
        char p_l1[320];
        char p_l2[320];
        char p_l3[320];
        char p_shdr[320];
        char p_dhdr[320];
        char p_dbin[320];
        char p_du[320];
        snprintf(p_data, sizeof(p_data), "%s/data.bin", dir);
        snprintf(p_empty, sizeof(p_empty), "%s/empty.bin", dir);
        snprintf(p_all256, sizeof(p_all256), "%s/all256.bin", dir);
        snprintf(p_stream, sizeof(p_stream), "%s/stream.bin", dir);
        snprintf(p_adir, sizeof(p_adir), "%s/adir", dir);
        snprintf(p_qdir, sizeof(p_qdir), "%s/qdir", dir);
        snprintf(p_qfile, sizeof(p_qfile), "%s/qdir/q.bin", dir);
        snprintf(p_qadir, sizeof(p_qadir), "%s/qdir/adir", dir);
        snprintf(p_idir, sizeof(p_idir), "%s/idir", dir);
        snprintf(p_ifile, sizeof(p_ifile), "%s/idir/i.bin", dir);
        snprintf(p_sdir, sizeof(p_sdir), "%s/sdir", dir);
        snprintf(p_sfile, sizeof(p_sfile), "%s/sdir/s.bin", dir);
        snprintf(p_afdir, sizeof(p_afdir), "%s/afterdir", dir);
        snprintf(p_affile, sizeof(p_affile), "%s/afterdir/af.bin", dir);
        snprintf(p_sub, sizeof(p_sub), "%s/sub", dir);
        snprintf(p_subbin, sizeof(p_subbin), "%s/sub/sub.bin", dir);
        snprintf(p_subhdr, sizeof(p_subhdr), "%s/sub/hdr.h", dir);
        snprintf(p_unit, sizeof(p_unit), "%s/unit.c", dir);
        snprintf(p_iso, sizeof(p_iso), "%s/iso", dir);
        snprintf(p_d1, sizeof(p_d1), "%s/iso/d1", dir);
        snprintf(p_d2, sizeof(p_d2), "%s/iso/d2", dir);
        snprintf(p_d3, sizeof(p_d3), "%s/iso/d3", dir);
        snprintf(p_u1, sizeof(p_u1), "%s/iso/d1/u.c", dir);
        snprintf(p_u2, sizeof(p_u2), "%s/iso/d2/u.c", dir);
        snprintf(p_u3, sizeof(p_u3), "%s/iso/d3/u.c", dir);
        snprintf(p_l1, sizeof(p_l1), "%s/iso/d1/local.bin", dir);
        snprintf(p_l2, sizeof(p_l2), "%s/iso/d2/local.bin", dir);
        snprintf(p_l3, sizeof(p_l3), "%s/iso/d3/local.bin", dir);
        snprintf(p_shdr, sizeof(p_shdr), "%s/iso/shared.h", dir);
        snprintf(p_dhdr, sizeof(p_dhdr), "%s/iso/dyn.h", dir);
        snprintf(p_dbin, sizeof(p_dbin), "%s/iso/dyn.bin", dir);
        snprintf(p_du, sizeof(p_du), "%s/iso/dyn_u.c", dir);

        const bool dirs_ok = mkdir(p_adir, 0700) == 0 && mkdir(p_qdir, 0700) == 0 && mkdir(p_idir, 0700) == 0 &&
                             mkdir(p_sdir, 0700) == 0 && mkdir(p_afdir, 0700) == 0 && mkdir(p_sub, 0700) == 0 &&
                             mkdir(p_iso, 0700) == 0 && mkdir(p_d1, 0700) == 0 && mkdir(p_d2, 0700) == 0 &&
                             mkdir(p_d3, 0700) == 0;
        char all256_buf[256];
        for (uint32_t i = 0u; i < 256u; i += 1u)
        {
            all256_buf[i] = (char)i;
        }
        char stream_buf[16385];
        for (uint32_t i = 0u; i < 16385u; i += 1u)
        {
            stream_buf[i] = (char)((i * 131u + 7u) & 0xffu);
        }
        const bool files_ok = dirs_ok &&
                              wf_write_test_bytes(p_data, "ABCD", 4u) &&
                              wf_write_test_bytes(p_empty, "", 0u) &&
                              wf_write_test_bytes(p_all256, all256_buf, sizeof(all256_buf)) &&
                              wf_write_test_bytes(p_stream, stream_buf, sizeof(stream_buf)) &&
                              wf_write_test_bytes(p_qfile, "QQ", 2u) &&
                              wf_write_test_bytes(p_qadir, "QD", 2u) &&
                              wf_write_test_bytes(p_ifile, "II", 2u) &&
                              wf_write_test_bytes(p_sfile, "SS", 2u) &&
                              wf_write_test_bytes(p_affile, "AF", 2u) &&
                              wf_write_test_bytes(p_subbin, "SUB", 3u) &&
                              wf_write_test_bytes(p_l1, "AB", 2u) &&
                              wf_write_test_bytes(p_l2, "", 0u) &&
                              wf_write_test_bytes(p_l3, "Z", 1u);
        static const char sub_hdr_src[] =
            "static const unsigned char sub_bytes[] = {\n"
            "#embed \"sub.bin\"\n"
            "};\n"
            "_Static_assert(sizeof sub_bytes == 3, \"sub\");\n";
        static const char iso_hdr_src[] =
            "#ifndef ISO_EMB_SHARED_H\n"
            "#define ISO_EMB_SHARED_H\n"
            "#define ISO_EMB_SPEC \"local.bin\" limit(1) if_empty(99)\n"
            "#endif\n";
        static const char iso_unit_src[] =
            "#include \"shared.h\"\n"
            "enum { WF_EMB_ISO = \n"
            "#embed ISO_EMB_SPEC\n"
            "};\n"
            "int get(void) { return WF_EMB_ISO; }\n";
        static const char dyn_hdr_src[] =
            "#ifndef ISO_EMB_DYN_H\n"
            "#define ISO_EMB_DYN_H\n"
            "enum { WF_EMB_DYN = \n"
            "#embed \"dyn.bin\" limit(1) if_empty(77)\n"
            "};\n"
            "#endif\n";
        static const char dyn_unit_src[] =
            "#include \"dyn.h\"\n"
            "int get(void) { return WF_EMB_DYN; }\n";
        const bool hdrs_ok = files_ok &&
                             wf_write_test_bytes(p_subhdr, sub_hdr_src, sizeof(sub_hdr_src) - 1u) &&
                             wf_write_test_bytes(p_shdr, iso_hdr_src, sizeof(iso_hdr_src) - 1u) &&
                             wf_write_test_bytes(p_dhdr, dyn_hdr_src, sizeof(dyn_hdr_src) - 1u) &&
                             wf_write_test_bytes(p_du, dyn_unit_src, sizeof(dyn_unit_src) - 1u) &&
                             wf_write_test_bytes(p_u1, iso_unit_src, sizeof(iso_unit_src) - 1u) &&
                             wf_write_test_bytes(p_u2, iso_unit_src, sizeof(iso_unit_src) - 1u) &&
                             wf_write_test_bytes(p_u3, iso_unit_src, sizeof(iso_unit_src) - 1u);
        if (!hdrs_ok)
        {
            fprintf(stderr, "FAIL: wf_test_c23_embed fixture setup failed\n");
        }
        else if (wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_BATCH))
        {
            static const char pos_src[] =
                "#include \"sub/hdr.h\"\n"
                "int fn_not_macro(int x) { return x * 2; }\n"
                "#define B_DATA \"data.bin\"\n"
                "#define B_SPEC \"data.bin\" limit(2) prefix(7,) suffix(,9) if_empty(42)\n"
                "#define B_LIM 2\n"
                "#define B_P 11\n"
                "#define B_S 22\n"
                "#define B_CALL fn_not_macro\n"
                "#define fn_not_macro(x) ((x) + 1000)\n"
                "enum {\n"
                "    E_FIRST =\n"
                "#embed \"data.bin\" limit(1)\n"
                "    ,\n"
                "    E_EMPTY =\n"
                "#embed \"empty.bin\" if_empty(42)\n"
                "    ,\n"
                "    E_LIM0 =\n"
                "#embed \"data.bin\" limit(0) prefix(7,) suffix(,9) if_empty(42)\n"
                "    ,\n"
                "    E_EXPR = 10 +\n"
                "#embed B_DATA limit(__has_embed(\"data.bin\"))\n"
                "    ,\n"
                "    E_Q =\n"
                "#embed \"q.bin\" limit(1)\n"
                "    ,\n"
                "    E_DIRSKIP =\n"
                "#embed \"adir\" limit(1)\n"
                "    ,\n"
                "    E_I =\n"
                "#embed <i.bin> limit(1)\n"
                "    ,\n"
                "    E_SYS =\n"
                "#embed <s.bin> limit(1)\n"
                "    ,\n"
                "    E_AF =\n"
                "#embed <af.bin> limit(1)\n"
                "};\n"
                "_Static_assert(E_FIRST == 65 && E_EMPTY == 42 && E_LIM0 == 42 && E_EXPR == 75, \"enums\");\n"
                "_Static_assert(E_Q == 81 && E_DIRSKIP == 81 && E_I == 73 && E_SYS == 83 && E_AF == 65, \"search\");\n"
                "static const unsigned char b_comb[] = {\n"
                "#embed \"data.bin\" limit(B_LIM) prefix(7,) suffix(,9) if_empty(42)\n"
                "};\n"
                "static const unsigned char b_spec[] = {\n"
                "#embed B_SPEC\n"
                "};\n"
                "static const unsigned char b_dunder[] = {\n"
                "#embed \"data.bin\" __limit__(2) __prefix__(7,) __suffix__(,9) __if_empty__(42)\n"
                "};\n"
                "static const unsigned char b_empty[] = { 0,\n"
                "#embed \"empty.bin\"\n"
                "};\n"
                "static const unsigned char b_digraph[] = {\n"
                "%:embed \"data.bin\" limit(2)\n"
                "};\n"
                "static const unsigned char b_splice[] = {\n"
                "#em\\\n"
                "bed \"da\\\n"
                "ta.bin\" \\\n"
                "  limit(2) \\\n"
                "  prefix(B_P,) \\\n"
                "  suffix(,B_S)\n"
                "};\n"
                "static const unsigned char b_all256[] = {\n"
                "#embed \"all256.bin\"\n"
                "};\n"
                "static const unsigned char b_stream[] = {\n"
                "#embed \"stream.bin\" prefix(3,) suffix(,4)\n"
                "};\n"
                "static const unsigned char b_stray_unused[] = {\n"
                "#embed \"data.bin\" limit(1) prefix() suffix() if_empty(@)\n"
                "};\n"
                "_Static_assert(sizeof b_comb == 4 && sizeof b_spec == 4 && sizeof b_dunder == 4, \"comb\");\n"
                "_Static_assert(sizeof b_empty == 1 && sizeof b_digraph == 2 && sizeof b_splice == 4, \"misc\");\n"
                "_Static_assert(sizeof b_all256 == 256 && sizeof b_stream == 16387 && sizeof b_stray_unused == 1, \"sizes\");\n"
                "#if 0\n"
                "#embed \"__buster_missing_6868.bin\" limit(-1) vendor::bad(1)\n"
                "#endif\n"
                "static int sum4(int a, int b, int c, int d) { return a + b + c + d; }\n"
                "int use_embed(void)\n"
                "{\n"
                "    const int s = sum4(\n"
                "#embed \"data.bin\"\n"
                "    );\n"
                "    const int comma_v = (\n"
                "#embed \"data.bin\"\n"
                "    );\n"
                "    const int call_v =\n"
                "#embed \"empty.bin\" if_empty(B_CALL)\n"
                "    (5);\n"
                "    return s + comma_v + call_v + b_stream[16385] + b_stream[16386] + sub_bytes[0];\n"
                "}\n"
                "enum { WF_EMB_RUN = 123 };\n";
            static const char early_active_src[] =
                "static const unsigned char b[] = {\n"
                "#embed \"data.bin\"\n"
                "};\n";
            static const char early_inactive_src[] =
                "#if 0\n"
                "static const unsigned char b[] = {\n"
                "#embed \"data.bin\" limit(-1)\n"
                "};\n"
                "#endif\n"
                "enum { WF_EMB_EARLY = 55 };\n";
            static const char* const c23_stds[] = { "-std=c23", "-std=c2x", "-std=iso9899:2024", "-std=gnu23", "-std=gnu2x" };
            static const char* const early_stds[] = {
                NULL, "-ansi", "-std=c90", "-std=gnu90", "-std=iso9899:199409",
                "-std=c99", "-std=gnu99", "-std=c11", "-std=gnu11", "-std=c17", "-std=gnu17",
            };
            static const uint32_t tile_targets[] = { 0u, 16u, 32u };

            ok = true;
            for (uint32_t m = 0u; ok && m < (uint32_t)(sizeof(c23_stds) / sizeof(c23_stds[0])); m += 1u)
            {
                const uint32_t ntt = m == 0u ? 3u : 1u;
                for (uint32_t tti = 0u; ok && tti < ntt; tti += 1u)
                {
                    if (!wf_write_test_bytes(p_unit, pos_src, sizeof(pos_src) - 1u))
                    {
                        ok = false;
                    }
                    else
                    {
                        WfCli cli;
                        memset(&cli, 0, sizeof(cli));
                        cli.tool = "buster-wf";
                        char* av[16];
                        int ac = 0;
                        av[ac++] = "buster-wf";
                        av[ac++] = "-c";
                        av[ac++] = (char*)c23_stds[m];
                        av[ac++] = "-iquote";
                        av[ac++] = p_qdir;
                        av[ac++] = "-I";
                        av[ac++] = p_idir;
                        av[ac++] = "-isystem";
                        av[ac++] = p_sdir;
                        av[ac++] = "-idirafter";
                        av[ac++] = p_afdir;
                        av[ac++] = p_unit;
                        for (int ai = 1; ai < ac; ai += 1)
                        {
                            wf_cli_take(&cli, ac, av, &ai);
                        }
                        wf_cli_apply(&cli, &eng);
                        eng.tile_target = tile_targets[tti];
                        wf_engine_reset_warm(&eng);
                        const bool built = wf_cli_check(&cli) && wf_read_source_into_slab(&eng, p_unit) && wf_compile_memory(&eng, false);
                        int got = -1;
                        if (built)
                        {
                            for (uint32_t id = 1u; id <= eng.ident_count; id += 1u)
                            {
                                if (eng.ident_str_len[id] == 10u && memcmp(wf_ident_ptr(&eng, id), "WF_EMB_RUN", 10u) == 0)
                                {
                                    got = (int)wf_val_disp(eng.binds[id]);
                                    break;
                                }
                            }
                        }
                        eng.tile_target = 0u;
                        if (!built || got != 123 || eng.embed_stream != NULL)
                        {
                            fprintf(stderr, "FAIL: wf_test_c23_embed positive %s tile=%u built=%d got=%d reason=%s\n",
                                    c23_stds[m], tile_targets[tti], (int)built, got, eng.fail_reason != NULL ? eng.fail_reason : "(none)");
                            ok = false;
                        }
                    }
                }
            }

            for (uint32_t m = 0u; ok && m < (uint32_t)(sizeof(early_stds) / sizeof(early_stds[0])); m += 1u)
            {
                for (uint32_t kind = 0u; ok && kind < 2u; kind += 1u)
                {
                    const char* const src = kind == 0u ? early_active_src : early_inactive_src;
                    const size_t slen = kind == 0u ? (sizeof(early_active_src) - 1u) : (sizeof(early_inactive_src) - 1u);
                    if (!wf_write_test_bytes(p_unit, src, slen))
                    {
                        ok = false;
                    }
                    else
                    {
                        WfCli cli;
                        memset(&cli, 0, sizeof(cli));
                        cli.tool = "buster-wf";
                        char* av[6];
                        int ac = 0;
                        av[ac++] = "buster-wf";
                        av[ac++] = "-c";
                        if (early_stds[m] != NULL)
                        {
                            av[ac++] = (char*)early_stds[m];
                        }
                        av[ac++] = p_unit;
                        for (int ai = 1; ai < ac; ai += 1)
                        {
                            wf_cli_take(&cli, ac, av, &ai);
                        }
                        wf_cli_apply(&cli, &eng);
                        wf_engine_reset_warm(&eng);
                        const bool built = wf_cli_check(&cli) && wf_read_source_into_slab(&eng, p_unit) && wf_compile_memory(&eng, false);
                        if (kind == 0u)
                        {
                            if (built || eng.fail_reason == NULL || strstr(eng.fail_reason, "invalid preprocessing directive '#embed'") == NULL)
                            {
                                fprintf(stderr, "FAIL: wf_test_c23_embed early active %s built=%d reason=%s\n",
                                        early_stds[m] != NULL ? early_stds[m] : "(default)", (int)built,
                                        eng.fail_reason != NULL ? eng.fail_reason : "(none)");
                                ok = false;
                            }
                        }
                        else if (!built)
                        {
                            fprintf(stderr, "FAIL: wf_test_c23_embed early inactive %s reason=%s\n",
                                    early_stds[m] != NULL ? early_stds[m] : "(default)",
                                    eng.fail_reason != NULL ? eng.fail_reason : "(none)");
                            ok = false;
                        }
                    }
                }
            }

            static const char* const neg_cases[] = {
                "#embed\n",
                "#embed \"\"\n",
                "#embed <>\n",
                "#embed L\"data.bin\"\n",
                "#embed \"data.bin\n",
                "#embed <data.bin\n",
                "#embed \"__buster_missing_6868.bin\"\n",
                "#embed \"__buster_missing_6868.bin\" limit(0)\n",
                "#embed \"adir\"\n",
                "#embed \"data.bin\" bogus\n",
                "#embed \"data.bin\" bogus(1)\n",
                "#embed \"data.bin\" vendor::unsupported\n",
                "#embed \"data.bin\" vendor::unsupported(1, 2)\n",
                "#embed \"data.bin\" ::foo\n",
                "#embed \"data.bin\" foo::\n",
                "#embed \"data.bin\" foo:bar\n",
                "#embed \"data.bin\" a::b::c\n",
                "#embed \"data.bin\" limit\n",
                "#embed \"data.bin\" prefix\n",
                "#embed \"data.bin\" limit()\n",
                "#embed \"data.bin\" limit(-1)\n",
                "#embed \"data.bin\" limit(1 - 2)\n",
                "#embed \"data.bin\" limit(1 / 0)\n",
                "#define X 1\n#embed \"data.bin\" limit(defined(X))\n",
                "#embed \"data.bin\" limit(1, 0)\n",
                "#embed \"data.bin\" limit(1.5)\n",
                "#embed \"data.bin\" limit(\"x\")\n",
                "#embed \"data.bin\" limit(1) limit(2)\n",
                "#embed \"data.bin\" limit(1) __limit__(2)\n",
                "#embed \"data.bin\" prefix(1) __prefix__(2)\n",
                "#embed \"data.bin\" suffix(1) suffix(2)\n",
                "#embed \"data.bin\" if_empty(1) if_empty(2)\n",
                "#embed \"data.bin\" prefix({)\n",
                "#embed \"data.bin\" prefix([)\n",
                "#embed \"data.bin\" limit(1) 123\n",
                "int a[] = {\n#embed \"empty.bin\" if_empty(@)\n};\n",
                "int a[] = {\n#embed \"empty.bin\" if_empty(#)\n};\n",
                "#define BAD(a, b) a\nint a[] = {\n#embed \"data.bin\" limit(1) if_empty(BAD(1))\n};\n",
                "#define M(x) (x)\nint f(void) { return M(\n#embed \"data.bin\" limit(1)\n); }\n",
            };
            for (uint32_t ni = 0u; ok && ni < (uint32_t)(sizeof(neg_cases) / sizeof(neg_cases[0])); ni += 1u)
            {
                if (!wf_write_test_bytes(p_unit, neg_cases[ni], strlen(neg_cases[ni])))
                {
                    ok = false;
                }
                else
                {
                    WfCli cli;
                    memset(&cli, 0, sizeof(cli));
                    cli.tool = "buster-wf";
                    char* av[5];
                    int ac = 0;
                    av[ac++] = "buster-wf";
                    av[ac++] = "-c";
                    av[ac++] = "-std=c23";
                    av[ac++] = p_unit;
                    for (int ai = 1; ai < ac; ai += 1)
                    {
                        wf_cli_take(&cli, ac, av, &ai);
                    }
                    wf_cli_apply(&cli, &eng);
                    wf_engine_reset_warm(&eng);
                    const bool built = wf_read_source_into_slab(&eng, p_unit) && wf_compile_memory(&eng, false);
                    if (built || eng.fail_reason == NULL || eng.embed_stream != NULL)
                    {
                        fprintf(stderr, "FAIL: wf_test_c23_embed neg[%u] unexpectedly compiled: %s\n", ni, neg_cases[ni]);
                        ok = false;
                    }
                }
            }

            if (ok)
            {
                WfCli cli;
                memset(&cli, 0, sizeof(cli));
                cli.tool = "buster-wf";
                char* av[8];
                int ac = 0;
                av[ac++] = "buster-wf";
                av[ac++] = "-c";
                av[ac++] = "-std=c23";
                av[ac++] = "-I";
                av[ac++] = p_iso;
                av[ac++] = p_u1;
                av[ac++] = p_u2;
                av[ac++] = p_u3;
                for (int ai = 1; ai < ac; ai += 1)
                {
                    wf_cli_take(&cli, ac, av, &ai);
                }
                wf_cli_apply(&cli, &eng);
                const char* const units[3] = { p_u1, p_u2, p_u3 };
                const int wants[3] = { 65, 99, 90 };
                for (uint32_t ui = 0u; ok && ui < 3u; ui += 1u)
                {
                    wf_engine_reset_warm(&eng);
                    const bool built = wf_compile_unit_pooled(&eng, units[ui], false);
                    int got = -1;
                    if (built)
                    {
                        for (uint32_t id = 1u; id <= eng.ident_count; id += 1u)
                        {
                            if (eng.ident_str_len[id] == 10u && memcmp(wf_ident_ptr(&eng, id), "WF_EMB_ISO", 10u) == 0)
                            {
                                got = (int)wf_val_disp(eng.binds[id]);
                                break;
                            }
                        }
                    }
                    if (!built || got != wants[ui])
                    {
                        fprintf(stderr, "FAIL: wf_test_c23_embed batch unit %u built=%d got=%d want=%d reason=%s\n",
                                ui, (int)built, got, wants[ui], eng.fail_reason != NULL ? eng.fail_reason : "(none)");
                        ok = false;
                    }
                }
                const int dyn_wants[3] = { 65, 77, 88 };
                for (uint32_t di = 0u; ok && di < 3u; di += 1u)
                {
                    bool prep = false;
                    if (di == 0u)
                    {
                        prep = wf_write_test_bytes(p_dbin, "ABCD", 4u);
                    }
                    else if (di == 1u)
                    {
                        prep = wf_write_test_bytes(p_dbin, "", 0u);
                    }
                    else
                    {
                        prep = wf_write_test_bytes(p_dbin, "XY", 2u);
                    }
                    wf_engine_reset_warm(&eng);
                    const bool built = prep && wf_compile_unit_pooled(&eng, p_du, false);
                    int got = -1;
                    if (built)
                    {
                        for (uint32_t id = 1u; id <= eng.ident_count; id += 1u)
                        {
                            if (eng.ident_str_len[id] == 10u && memcmp(wf_ident_ptr(&eng, id), "WF_EMB_DYN", 10u) == 0)
                            {
                                got = (int)wf_val_disp(eng.binds[id]);
                                break;
                            }
                        }
                    }
                    if (!built || got != dyn_wants[di])
                    {
                        fprintf(stderr, "FAIL: wf_test_c23_embed dyn hdr step %u built=%d got=%d want=%d reason=%s\n",
                                di, (int)built, got, dyn_wants[di], eng.fail_reason != NULL ? eng.fail_reason : "(none)");
                        ok = false;
                    }
                }
            }

            if (ok)
            {
                printf("wf_test_c23_embed: PASS (5 C23/GNU23 modes + 3 tile targets, 11 early modes, 39 negative cases, 6 pooled batch/header steps)\n");
            }
            wf_engine_destroy(&eng);
        }

        (void)unlink(p_data);
        (void)unlink(p_empty);
        (void)unlink(p_all256);
        (void)unlink(p_stream);
        (void)unlink(p_qfile);
        (void)unlink(p_qadir);
        (void)unlink(p_ifile);
        (void)unlink(p_sfile);
        (void)unlink(p_affile);
        (void)unlink(p_subbin);
        (void)unlink(p_subhdr);
        (void)unlink(p_unit);
        (void)unlink(p_u1);
        (void)unlink(p_u2);
        (void)unlink(p_u3);
        (void)unlink(p_l1);
        (void)unlink(p_l2);
        (void)unlink(p_l3);
        (void)unlink(p_shdr);
        (void)unlink(p_dhdr);
        (void)unlink(p_dbin);
        (void)unlink(p_du);
        (void)rmdir(p_adir);
        (void)rmdir(p_qdir);
        (void)rmdir(p_idir);
        (void)rmdir(p_sdir);
        (void)rmdir(p_afdir);
        (void)rmdir(p_sub);
        (void)rmdir(p_d1);
        (void)rmdir(p_d2);
        (void)rmdir(p_d3);
        (void)rmdir(p_iso);
        (void)rmdir(dir);
    }
    return ok;
}

// A medium unit's compact 32 KiB str_pool must not enter pipe mode if promotion to the 8 MiB pipe pool fails; the
// pipe path must refuse and leave the compact pool valid for the serial fallback (#5349 review).
static bool wf_test_medium_pipe_promotion_guard(void)
{
    bool ok = false;
    if (wf_engine_init_ex(&eng, BUSTER_WF_SLAB_BYTES, BUSTER_WF_INIT_MEDIUM_UNIT))
    {
        const uint32_t cap_before = eng.str_pool_cap;
        const uintptr_t pool_ptr = (uintptr_t)eng.str_pool;
        const uintptr_t vbase = (uintptr_t)(eng.src_arena + BUSTER_WF_VFS_ARENA_BASE);
        // wf_grow_str_pool_cold declines while pipe_active is set, modelling a failed promotion allocation.
        eng.pipe_active = true;
        const bool pipe_taken = wf_compile_memory_pipe_cold(&eng, 0u, 0u, 0u, false);
        const bool promoted = wf_promote_all_for_pipe_cold(&eng);
        eng.pipe_active = false;
        const bool kept = eng.str_pool_cap == cap_before && (uintptr_t)eng.str_pool == pool_ptr &&
                          pool_ptr >= vbase && pool_ptr < vbase + BUSTER_WF_HUGE_PAGE;
        if (!pipe_taken && !promoted && kept && cap_before == 32768u)
        {
            printf("wf_test_medium_pipe_promotion_guard: refused, compact str_pool (%u B) kept, serial fallback\n",
                   eng.str_pool_cap);
            ok = true;
        }
        else
        {
            fprintf(stderr,
                    "FAIL: medium pipe promotion guard pipe_taken=%d promoted=%d kept=%d cap=%u->%u\n",
                    (int)pipe_taken, (int)promoted, (int)kept, cap_before, eng.str_pool_cap);
        }
        wf_engine_destroy(&eng);
    }
    return ok;
}

// #5521 M0.3 / #5535 / #5536 review regression test: exact lowered-CFG acyclicity & Hecht-Ullman
// reducibility must agree between braced and unbraced forms, catch nested irreducible cycles and
// Duff's device, classify reducible loops and acyclic functions accurately, isolate computed-goto
// functions as unresolved_indirect instead of adding conservative cross-edges, and mark OOM or
// unresolved branch targets as incomplete.
static bool wf_test_census_cfg(void)
{
    static const struct
    {
        const char* name;
        const char* src;
        uint64_t want_irred;
        uint64_t want_acyclic;
        uint64_t want_unresolved_ind;
        uint64_t want_incomplete;
    } cases[] = {
        {
            "irred_unbraced",
            "int f(int x, int y) { if (x) goto A; goto B; A: if (y) goto B; return 0; B: goto A; }\n",
            1u, 0u, 0u, 0u,
        },
        {
            "irred_braced",
            "int f(int x, int y) { if (x) { goto A; } goto B; A: if (y) { goto B; } return 0; B: goto A; }\n",
            1u, 0u, 0u, 0u,
        },
        {
            "irred_braced_stmt",
            "int f(int x, int y) { if (x) { x += 1; goto A; } goto B; A: if (y) { y -= 1; goto B; } return x; B: goto A; }\n",
            1u, 0u, 0u, 0u,
        },
        {
            "irred_nested_in_while",
            "int f(int z, int x, int y) { while (z > 0) { z -= 1; if (x) { goto A; } goto B; A: if (y) { goto B; } break; B: goto A; } return z; }\n",
            1u, 0u, 0u, 0u,
        },
        {
            "irred_duff",
            "int f(int n) { int s = 0; switch (n & 3) { case 0: do { s += 1; case 3: s += 2; case 2: s += 3; case 1: s += 4; } while ((n -= 4) > 0); } return s; }\n",
            1u, 0u, 0u, 0u,
        },
        {
            "irred_duff_jump_table",
            "#define C(k) case k: s += k;\n#define C8(k) C(k + 7) C(k + 6) C(k + 5) C(k + 4) C(k + 3) C(k + 2) C(k + 1) C(k)\n"
            "int f(int n) { int s = 0; switch (n & 63) { case 0: do { s += 1; C8(56) C8(48) C8(40) C8(32) C8(24) C8(16) C8(8) "
            "C(7) C(6) C(5) C(4) C(3) C(2) C(1) } while ((n -= 64) > 0); } return s; }\n",
            1u, 0u, 0u, 0u,
        },
        {
            "reducible_loop_and_alias_labels",
            "int f(int x, int y) { if (x) { goto L1; } else { goto L2; } L1: L2: while (y > 0) { y -= 1; if (y == 3) { goto done; } } done: return y; }\n",
            0u, 0u, 0u, 0u,
        },
        {
            "acyclic_if_else_fwd_goto",
            "int f(int x, int y) { if (x) { goto out; } else { y += 1; } out: return y; }\n",
            0u, 1u, 0u, 0u,
        },
        {
            "computed_goto_two_disjoint",
            "int f(int x) { void* p = x ? &&L1 : &&L2; goto *p; L1: { void* q = &&L3; goto *q; } L2: return 1; L3: return 2; }\n",
            0u, 0u, 1u, 0u,
        },
    };
    bool ok = true;
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]) && ok; i += 1u)
    {
        if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
        {
            fprintf(stderr, "FAIL: wf_test_census_cfg init (%s)\n", cases[i].name);
            ok = false;
            break;
        }
        WfCensus cen;
        memset(&cen, 0, sizeof(cen));
        eng.census = &cen;
        eng.trace_on = 1u;
        const size_t slen = strlen(cases[i].src);
        memcpy(eng.src_arena, cases[i].src, slen);
        memset(eng.src_arena + slen, 0, BUSTER_WF_SRC_PAD);
        eng.src = eng.src_arena;
        eng.src_len = (uint64_t)slen;
        eng.src_mapped_len = 0u;
        eng.src_arena_used = (uint32_t)(((slen + 4095u) & ~(size_t)4095u) + 4096u);
        wf_init_src_frame_0(&eng, cases[i].name, (uint64_t)slen);
        if (!wf_compile_memory(&eng, false))
        {
            fprintf(stderr, "FAIL: wf_test_census_cfg compile %s: %s\n", cases[i].name, eng.fail_reason != NULL ? eng.fail_reason : "err");
            ok = false;
        }
        else if (cen.funcs_total != 1u || cen.fn_irreducible_goto_duff != cases[i].want_irred ||
                 cen.fn_acyclic != cases[i].want_acyclic || cen.fn_cfg_unresolved_ind != cases[i].want_unresolved_ind ||
                 cen.fn_cfg_incomplete != cases[i].want_incomplete)
        {
            fprintf(stderr, "FAIL: wf_test_census_cfg %s: got funcs=%llu irred=%llu acyclic=%llu unres_ind=%llu incomp=%llu (want 1/%llu/%llu/%llu/%llu)\n",
                    cases[i].name, (unsigned long long)cen.funcs_total,
                    (unsigned long long)cen.fn_irreducible_goto_duff, (unsigned long long)cen.fn_acyclic,
                    (unsigned long long)cen.fn_cfg_unresolved_ind, (unsigned long long)cen.fn_cfg_incomplete,
                    (unsigned long long)cases[i].want_irred, (unsigned long long)cases[i].want_acyclic,
                    (unsigned long long)cases[i].want_unresolved_ind, (unsigned long long)cases[i].want_incomplete);
            ok = false;
        }
        wf_census_release_cold(&cen);
        wf_engine_destroy(&eng);
    }
    if (ok)
    {
        WfCensus cen;
        memset(&cen, 0, sizeof(cen));
        cen.cfg_oom = 1u;
        bool acyc = true;
        bool irred = true;
        bool unres = true;
        bool incomp = false;
        wf_census_analyze_lowered_cfg_cold(&cen, &acyc, &irred, &unres, &incomp);
        if (!incomp || acyc || irred || unres)
        {
            fprintf(stderr, "FAIL: wf_test_census_cfg incomplete_oom_guard: got acyc=%d irred=%d unres=%d incomp=%d\n",
                    (int)acyc, (int)irred, (int)unres, (int)incomp);
            ok = false;
        }
    }
    if (ok)
    {
        WfCensus cen;
        memset(&cen, 0, sizeof(cen));
        WfCfgEv ev = { .lbl = 999u, .op = (uint8_t)WF_CFG_EV_JMP, .pad = { 0u, 0u, 0u } };
        cen.cfg_evs = &ev;
        cen.cfg_ev_count = 1u;
        bool acyc = true;
        bool irred = true;
        bool unres = true;
        bool incomp = false;
        wf_census_analyze_lowered_cfg_cold(&cen, &acyc, &irred, &unres, &incomp);
        if (!incomp || acyc || irred || unres)
        {
            fprintf(stderr, "FAIL: wf_test_census_cfg incomplete_missing_lbl: got acyc=%d irred=%d unres=%d incomp=%d\n",
                    (int)acyc, (int)irred, (int)unres, (int)incomp);
            ok = false;
        }
    }
    if (ok)
    {
        printf("wf_test_census_cfg: PASS (%zu/11 exact lowered-CFG + unresolved-indirect + incomplete cases)\n",
               (sizeof(cases) / sizeof(cases[0])) + 2u);
    }
    return ok;
}

static bool wf_test_census_skip_expect(const WfCensus* cen);

// C3 (#5715): the skip census counts inert tokens by arm in the trace build and leaves the production build alone.
static bool wf_test_census_skip(void)
{
    bool ok = false;
    if (wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
    {
        static const char src[] =
            "__extension__ ;\n"
            "_Static_assert(1, \"ok\");\n"
            "int f(void)\n"
            "{\n"
            "    ;\n"
            "    __extension__ f(); ;\n"
            "    _Static_assert(1, \"ok\");\n"
            "    ((void)(0));\n"
            "    return 0;\n"
            "}\n";
        WfCensus cen;
        memset(&cen, 0, sizeof(cen));
        eng.census = &cen;
        eng.trace_on = 1u;
        const size_t slen = strlen(src);
        memcpy(eng.src_arena, src, slen);
        memset(eng.src_arena + slen, 0, BUSTER_WF_SRC_PAD);
        eng.src = eng.src_arena;
        eng.src_len = (uint64_t)slen;
        eng.src_mapped_len = 0u;
        eng.src_arena_used = (uint32_t)(((slen + 4095u) & ~(size_t)4095u) + 4096u);
        wf_init_src_frame_0(&eng, "census_skip.c", (uint64_t)slen);
        if (!wf_compile_memory(&eng, false))
        {
            fprintf(stderr, "FAIL: wf_test_census_skip compile: %s\n", eng.fail_reason != NULL ? eng.fail_reason : "err");
        }
        else if (cen.skip_toks[WF_CSKIP_FILE_SEMI] != 1u || cen.skip_toks[WF_CSKIP_FILE_EXTENSION] != 1u ||
                 cen.skip_toks[WF_CSKIP_STMT_SEMI] != 2u || cen.skip_toks[WF_CSKIP_STMT_EXTENSION] != 1u ||
                 cen.skip_toks[WF_CSKIP_STMT_ASSERT_VOID0] != 9u || cen.skip_hits[WF_CSKIP_STMT_ASSERT_VOID0] != 1u ||
                 cen.skip_toks[WF_CSKIP_FILE_STATIC_ASSERT] == 0u || cen.skip_toks[WF_CSKIP_STMT_STATIC_ASSERT] == 0u)
        {
            fprintf(stderr,
                    "FAIL: wf_test_census_skip counts: file_semi=%llu file_ext=%llu stmt_semi=%llu stmt_ext=%llu void0=%llu/%llu file_assert=%llu stmt_assert=%llu\n",
                    (unsigned long long)cen.skip_toks[WF_CSKIP_FILE_SEMI], (unsigned long long)cen.skip_toks[WF_CSKIP_FILE_EXTENSION],
                    (unsigned long long)cen.skip_toks[WF_CSKIP_STMT_SEMI], (unsigned long long)cen.skip_toks[WF_CSKIP_STMT_EXTENSION],
                    (unsigned long long)cen.skip_toks[WF_CSKIP_STMT_ASSERT_VOID0], (unsigned long long)cen.skip_hits[WF_CSKIP_STMT_ASSERT_VOID0],
                    (unsigned long long)cen.skip_toks[WF_CSKIP_FILE_STATIC_ASSERT], (unsigned long long)cen.skip_toks[WF_CSKIP_STMT_STATIC_ASSERT]);
        }
        else if (!wf_test_census_skip_expect(&cen))
        {
            ok = false;
        }
        else
        {
            printf("wf_test_census_skip: PASS (file/stmt inert tokens, the 9-token assert pattern, and reviewed-list checks)\n");
            ok = true;
        }
        wf_census_release_cold(&cen);
        wf_engine_destroy(&eng);
    }
    else
    {
        fprintf(stderr, "FAIL: wf_test_census_skip init\n");
    }
    return ok;
}

// Compiles src in the trace build with a silent `p += 1` before the seed-th statement or `}` of its bodies (none for 0).
// Returns whether it compiled; *seeded says whether the fault was planted.
static bool wf_test_seed_compile(const char* src, uint32_t seed, bool* seeded, char* reason, size_t reason_cap)
{
    bool ok = false;
    *seeded = false;
    if (wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
    {
        WfCensus cen;
        memset(&cen, 0, sizeof(cen));
        cen.seed_skip = seed;
        eng.census = &cen;
        eng.trace_on = 1u;
        const size_t slen = strlen(src);
        memcpy(eng.src_arena, src, slen);
        memset(eng.src_arena + slen, 0, BUSTER_WF_SRC_PAD);
        eng.src = eng.src_arena;
        eng.src_len = (uint64_t)slen;
        eng.src_mapped_len = 0u;
        eng.src_arena_used = (uint32_t)(((slen + 4095u) & ~(size_t)4095u) + 4096u);
        wf_init_src_frame_0(&eng, "seed_skip.c", (uint64_t)slen);
        ok = wf_compile_memory(&eng, false);
        snprintf(reason, reason_cap, "%s", eng.fail_reason != NULL ? eng.fail_reason : "none");
        *seeded = cen.seeded_kind != 0u;
        wf_census_release_cold(&cen);
        wf_engine_destroy(&eng);
    }
    return ok;
}

// The body's total (#5836): a silent step over any one token between two statements fails the compile, though no arm
// counts it. The unit leaves out what can be dropped without a trace: an empty statement, a `for` body's `{`, whose block
// the header has opened, and a `do`, which leaves a statement and a `while` loop.
static bool wf_test_seed_skip(void)
{
    static const char src[] =
        "int g(int);\n"
        "int h(void);\n"
        "int f(int a, int *p)\n"
        "{\n"
        "    int x = a, y;\n"
        "    y = x;\n"
        "    *p = y;\n"
        "    g(x);\n"
        "    (x)++;\n"
        "    -x;\n"
        "    if (a) { g(1); h(); } else { g(2); }\n"
        "    if (x) y = 2; else y = 3;\n"
        "    while (a) { a--; if (a == 3) break; if (a == 4) { continue; } x += a; }\n"
        "    for (int i = 0; i < 3; i++) g(i);\n"
        "    switch (x) { case 1: y = 4; break; case 2: { y = 5; } default: g(y); }\n"
        "    if (y == 9) goto out;\n"
        "    static int s = 3;\n"
        "    s = ({ int t = x; t + 1; });\n"
        "    return s + y;\n"
        "out:\n"
        "    return g(x);\n"
        "}\n"
        "void v(void) { h(); }\n";
    bool ok = true;
    bool seeded = false;
    char reason[256];
    if (!wf_test_seed_compile(src, 0u, &seeded, reason, sizeof(reason)))
    {
        fprintf(stderr, "FAIL: wf_test_seed_skip: the unit without a fault: %s\n", reason);
        ok = false;
    }
    uint32_t planted = 0u;
    bool more = ok;
    while (more)
    {
        const bool compiled = wf_test_seed_compile(src, planted + 1u, &seeded, reason, sizeof(reason));
        more = seeded;
        planted += seeded ? 1u : 0u;
        if (seeded && compiled)
        {
            fprintf(stderr, "FAIL: wf_test_seed_skip: the token dropped before statement %u was not noticed\n", planted);
            ok = false;
        }
    }
    if (ok && planted < 40u)
    {
        fprintf(stderr, "FAIL: wf_test_seed_skip: only %u faults planted\n", planted);
        ok = false;
    }
    if (ok)
    {
        printf("wf_test_seed_skip: PASS (%u silent one-token steps, each refused)\n", planted);
    }
    return ok;
}

static int wf_run_oracle_test(void)
{
    int result;
    bool done = false;
    static const char test_src[] =
        "/* Comprehensive C17 wavefront vs clang -O2 differential test */\n"
        "#define MAGIC_ADD 17\n"
        "#define WF_FLAG_EMPTY\n"
        "#define WF_VER (2)\n"
        "#if 0\n"
        "int broken_skipped(void) { return @@@; }\n"
        "#elif defined(WF_FLAG_EMPTY) && (WF_VER == 1)\n"
        "int broken_skipped2(void) { return $$$; }\n"
        "#elif defined(WF_FLAG_EMPTY) && \\\n"
        "      (WF_VER == 2)\n"
        "#define PP_BONUS 23\n"
        "#else\n"
        "#define PP_BONUS 999\n"
        "#endif\n"
        "#ifdef WF_FLAG_EMPTY\n"
        "#undef WF_FLAG_EMPTY\n"
        "#endif\n"
        "#ifndef WF_FLAG_EMPTY\n"
        "#define PP_BONUS2 5\n"
        "#else\n"
        "#define PP_BONUS2 777\n"
        "#endif\n"
        "struct Node { int a; int b; long c; struct Node* next; int vals[4]; };\n"
        "typedef struct Node Node;\n"
        "static int g_counter = 100;\n"
        "static int g_tbl[6] = { 2, 3, 5, 7, 11, 13 };\n"
        "int helper6(int a, int b, int c, int d, int e, int f) {\n"
        "    return (a - b - c) + (d * e) - f + MAGIC_ADD + PP_BONUS - PP_BONUS2;\n"
        "}\n"
        "int arith_precedence(int x, int y, int z) {\n"
        "    int r1 = x + y * z - (x - y) * 3;\n"
        "    int r2 = ((x << 2) | (y & 15)) ^ (~z);\n"
        "    int r3 = (x * 7 + 13) / (y | 1) + (x * 7 + 13) % (y | 1);\n"
        "    int r4 = (x < y) + (y <= z) * 2 + (x == z) * 4 + (x != y) * 8 + (!z) * 16;\n"
        "    return r1 + r2 + r3 + r4;\n"
        "}\n"
        "int loops_and_structs(int n) {\n"
        "    Node nd;\n"
        "    nd.a = 5;\n"
        "    nd.b = 11;\n"
        "    nd.c = 1000;\n"
        "    nd.next = &nd;\n"
        "    for (int i = 0; i < 4; i += 1) { nd.vals[i] = (i + 1) * 10; }\n"
        "    Node* p = nd.next;\n"
        "    int sum = 0;\n"
        "    int k = 0;\n"
        "    while (k < n) {\n"
        "        if ((k & 1) == 0) { sum += p->vals[k & 3] + p->a; }\n"
        "        else { sum -= p->b; }\n"
        "        k += 1;\n"
        "        if (k == 12) { break; }\n"
        "    }\n"
        "    g_counter += sum;\n"
        "    return sum + g_tbl[n % 6] + (int)p->c + g_counter;\n"
        "}\n"
        "int pointers_and_calls(int a, int b) {\n"
        "    int arr[8];\n"
        "    int* ptr = arr;\n"
        "    for (int i = 0; i < 8; i += 1) { *(ptr + i) = i * a + b; }\n"
        "    int s = 0;\n"
        "    for (int i = 0; i < 8; i += 1) { s += ptr[i]; }\n"
        "    return s + helper6(a, b, arr[2], arr[3], arr[4], arr[5]);\n"
        "}\n"
        "static void wf_set_to(int* p, int v) { *p = v; }\n"
        "#define WF_LVALUE(v) (v)\n"
        "int address_of_parens(int n) {\n"
        "    int x = 1;\n"
        "    int* p = &((x));\n"
        "    *p = n;\n"
        "    int y = 3;\n"
        "    wf_set_to(&(WF_LVALUE(y)), 2);\n"
        "    int z = 5;\n"
        "    wf_set_to(&*&z, 4);\n"
        "    int w = 6;\n"
        "    wf_set_to(&(((w))), 8);\n"
        "    return x * 1000 + y * 100 + z * 10 + w;\n"
        "}\n"
        "static void void_noop_end(void) { ((void)(0)); }\n"
        "int void_noop_stmts(int n) {\n"
        "    int r = 0;\n"
        "    void_noop_end();\n"
        "    ((void)(0));\n"
        "    ((void)0);\n"
        "    (void)0;\n"
        "    (void)n;\n"
        "    (void)(n);\n"
        "    ((void)(n));\n"
        "    if (n > 0) ((void)(0)); else r += 100;\n"
        "    if (n < 0) ((void)(0)); else r += 10;\n"
        "    if (n > 0) ((void)0); else r += 200;\n"
        "    if (n < 0) (void)n; else r += 20;\n"
        "    if (n < 0) (void)(n); else r += 30;\n"
        "    if (n < 0) ((void)(n)); else r += 40;\n"
        "    int i = 0;\n"
        "    while (i < 3) { i += 1; ((void)(0)); }\n"
        "    for (int j = 0; j < 2; j += 1) ((void)(0));\n"
        "    do ((void)(0)); while (0);\n"
        "    r += i;\n"
        "    ((void)(0));\n"
        "    return r;\n"
        "}\n"
        // A hit, a changed binding and a collision in the operand sum. Keep
        // the expression long enough to cross the 64-token mask boundary.
        "#define MIX(a,b) (((x + (a)) ^ (y + (b))) + ((y & 31) ^ (x | 3)))\n"
        "#define LONG(a,b) ((MIX(a,b) ^ MIX(b,a)) + MIX(a,b) + (x * 7))\n"
        "int mix1(int x, int y) { return LONG(3, 5); }\n"
        "int mix2(int x, int y) { return LONG(3, 5); }\n"
        "int mix3(int y, int x) { return LONG(3, 5); }\n"
        "int mix4(int y, int x) { return LONG(5, 3); }\n"
        "int mix5(int y, int x) { int r = LONG(5, 3); return r + 1; }\n"
        "int wf_test_main(void) {\n"
        "    int a = arith_precedence(19, 5, 7);\n"
        "    int b = loops_and_structs(15);\n"
        "    int c = pointers_and_calls(3, 11);\n"
        "    int d = helper6(100, 30, 10, 4, 5, 2);\n"
        "    int e = address_of_parens(7);\n"
        "    int f = void_noop_stmts(5) ^ (void_noop_stmts(-5) * 3);\n"
        "    int g = mix1(4, 17) + mix2(5, 11) + mix3(9, 19) + mix4(3, 10) + mix5(9, 7);\n"
        "    return a ^ (b * 3) ^ (c * 5) ^ d ^ (e * 7) ^ (f * 11) ^ g;\n"
        "}\n";

    static const char harness_src[] =
        "#include <stdio.h>\n"
        "int wf_test_main(void);\n"
        "int main(void) { printf(\"%d\\n\", wf_test_main()); return 0; }\n";

    // Every --test run uses its own directory under TMPDIR (or /tmp), so stale files from another user in /tmp (#5470)
    // or concurrent runs cannot collide with the oracle's intermediates.
    char work[PATH_MAX];
    const char* const tmp = getenv("TMPDIR");
    snprintf(work, sizeof(work), "%s/wf_test.XXXXXX", tmp != NULL && tmp[0] != '\0' ? tmp : "/tmp");
    const bool work_ok = mkdtemp(work) != NULL && chdir(work) == 0;
    FILE* f = work_ok ? fopen("wf_test_unit.c", "wb") : NULL;
    if (f == NULL)
    {
        fprintf(stderr, "FAIL: cannot create %s/wf_test_unit.c\n", work);
        result = 1;
    }
    else
    {
        fwrite(test_src, 1u, sizeof(test_src) - 1u, f);
        fclose(f);

        f = fopen("wf_test_harness.c", "wb");
        if (f == NULL)
        {
            result = 1;
        }
        else
        {
            fwrite(harness_src, 1u, sizeof(harness_src) - 1u, f);
            fclose(f);

            if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
            {
                fprintf(stderr, "wf_engine_init failed\n");
                result = 1;
            }
            else
            {
                if (!wf_read_source_into_slab(&eng, "wf_test_unit.c") ||
                    !wf_compile_memory(&eng, true) ||
                    !wf_write_elf_file(&eng, "wf_test_unit.o"))
                {
                    fprintf(stderr, "wavefront compile failed: %s\n", eng.fail_reason != NULL ? eng.fail_reason : "unknown");
                    wf_engine_destroy(&eng);
                    result = 1;
                }
                else
                {
                    // A previous translation unit can leave a wide prefix in an alignment
                    // gap just before a stringified argument. Exercise the real sizeof path.
                    const uint32_t gap = (eng.src_arena_used + 15u) & ~7u;
                    eng.src_arena_used = gap - 1u;
                    eng.src_arena[gap - 2u] = 0u;
                    eng.src_arena[gap - 1u] = 'L';
                    const WfPpTok str = wf_pp_stringify_cold(&eng, NULL, 0u, 0u, 0u);
                    eng.tile->kind[0] = WF_TOK_KW_SIZEOF;
                    eng.tile->kind[1] = WF_TOK_LPAREN;
                    eng.tile->kind[2] = WF_TOK_STR;
                    eng.tile->kind[3] = WF_TOK_RPAREN;
                    eng.tile->data[2] = str.data;
                    if (wf_eval_sizeof_size_cold(&eng, 0u, 4u, false, NULL) != 1u)
                    {
                        fprintf(stderr, "FAIL: stringification inherited a stale wide prefix\n");
                        wf_engine_destroy(&eng);
                        result = 1;
                    }
                    else
                    {
                        // The lexer reads whole 64-byte vectors, so its input is padded as a source buffer is (#5466:
                        // the -O0 sanitizer driver caught the bare literal's over-read).
                        static const char text[] = "L\"x\" u\"x\" U\"x\" u8\"x\" \"x\"";
                        uint8_t literals[sizeof(text) + 128u];
                        memset(literals, 0, sizeof(literals));
                        memcpy(literals, text, sizeof(text) - 1u);
                        const uint32_t widths[] = {4u, 2u, 4u, 1u, 1u};
                        WfPpTok toks[5];
                        const uint32_t count = wf_pp_lex_buffer_cold(&eng, literals, (uint32_t)(sizeof(text) - 1u), 0u, false, toks, 5u);
                        for (uint32_t i = 0u; i < 5u; i += 1u)
                        {
                            eng.tile->data[2] = i < count ? toks[i].data : 0u;
                            if (i >= count || toks[i].kind != WF_TOK_STR ||
                                wf_eval_sizeof_size_cold(&eng, 0u, 4u, false, NULL) != 2u * widths[i])
                            {
                                fprintf(stderr, "FAIL: incorrect width for copied string %u\n", i);
                                wf_engine_destroy(&eng);
                                result = 1;
                                done = true;
                                break;
                            }
                        }
                        if (!done)
                        {
                            wf_engine_destroy(&eng);

                            const int rc = system(
                                "clang -O2 wf_test_unit.c wf_test_harness.c -o wf_ref && "
                                "clang -O2 wf_test_unit.o wf_test_harness.c -o wf_got && "
                                "r1=$(./wf_ref) && r2=$(./wf_got) && "
                                "echo \"wf_test_main: clang=$r1 wavefront=$r2\" && test \"$r1\" = \"$r2\"");
                            if (rc != 0)
                            {
                                result = 1;
                            }
                            else
                            {
                                // M0 Test 2: > 32,768 floating-point literals must fail explicitly with eng.fail_reason (never silently drop).
                                {
                                    FILE* const ff = fopen("wf_test_fp33k.c", "wb");
                                    if (ff == NULL)
                                    {
                                        result = 1;
                                        done = true;
                                    }
                                    else
                                    {
                                        fputs("double wf_fp33k(void) {\n    double s = 0.0;\n", ff);
                                        for (uint32_t i = 0u; i < 33000u; i += 1u)
                                        {
                                            fprintf(ff, "    s += %u.5;\n", i + 1u);
                                        }
                                        fputs("    return s;\n}\n", ff);
                                        fclose(ff);

                                        if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
                                        {
                                            result = 1;
                                            done = true;
                                        }
                                        else
                                        {
                                            const bool rd = wf_read_source_into_slab(&eng, "wf_test_fp33k.c");
                                            const bool ok = rd && wf_compile_memory(&eng, false);
                                            const bool failed_cleanly = !ok && eng.failed && eng.fail_reason != NULL && eng.fail_reason[0] != '\0';
                                            printf("wf_test_fp33k_cap: ok=%d failed=%d reason=\"%s\"\n",
                                                   ok ? 1 : 0, eng.failed ? 1 : 0, eng.fail_reason != NULL ? eng.fail_reason : "(null)");
                                            wf_engine_destroy(&eng);
                                            if (!failed_cleanly)
                                            {
                                                fprintf(stderr, "FAIL: >32768 float literals did not fail cleanly with fail_reason\n");
                                                result = 1;
                                                done = true;
                                            }
                                        }
                                    }
                                }
                                if (!done)
                                {
                                    // M0 Test 3: Tile-straddling __LINE__ inside macros must produce bit-identical .o across
                                    // base_target 4,096 / 24,576 / 49,152 and match clang -O2 execution exactly!
                                    {
                                        FILE* const lf = fopen("wf_test_tile_line.c", "wb");
                                        if (lf == NULL)
                                        {
                                            result = 1;
                                            done = true;
                                        }
                                        else
                                        {
                                            fputs("#define MY_LINE __LINE__\n"
                                                  "#define LOG_ADD(a, b) ((a) + (b) + __LINE__)\n"
                                                  "#define WRAP_LINE(x) ((x) ^ MY_LINE)\n"
                                                  "#define MULTI_LINE_ADD(a, b, c) ( \\\n"
                                                  "    ((a) + __LINE__) ^ \\\n"
                                                  "    ((b) + MY_LINE) + \\\n"
                                                  "    (c) )\n"
                                                  "#define WIDE_LINE_EXPR(v) (((v) + __LINE__) ^ (MY_LINE * 3) + ((v) & 255) + __LINE__ + ((v) >> 1) - MY_LINE)\n",
                                                  lf);
                                            for (uint32_t fn = 0u; fn < 72u; fn += 1u)
                                            {
                                                fprintf(lf,
                                                        "int wf_line_fn_%u(int x) {\n"
                                                        "    int a = x + __LINE__;\n"
                                                        "    int b = MY_LINE;\n"
                                                        "    int c = LOG_ADD(a + %u, b * 3);\n"
                                                        "    int d = WRAP_LINE(c + %u);\n"
                                                        "    int e = MULTI_LINE_ADD(a, b + d, c ^ __LINE__);\n"
                                                        "    int f = WIDE_LINE_EXPR(a + b + c + d + e);\n"
                                                        "    int g = WIDE_LINE_EXPR(f ^ (x + %u));\n"
                                                        "    return a + b + c + d + e + f + g + __LINE__;\n"
                                                        "}\n",
                                                        fn, fn + 1u, fn + 7u, fn + 13u);
                                            }
                                            fputs("int wf_tile_line_main(void) {\n    int s = 0;\n", lf);
                                            for (uint32_t fn = 0u; fn < 72u; fn += 1u)
                                            {
                                                fprintf(lf, "    s = (s * 31) ^ wf_line_fn_%u(s + %u);\n", fn, fn + 3u);
                                            }
                                            fputs("    return s;\n}\n", lf);
                                            fclose(lf);

                                            FILE* const lh = fopen("wf_test_tile_line_harness.c", "wb");
                                            if (lh == NULL)
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                            else
                                            {
                                                fputs("#include <stdio.h>\nint wf_tile_line_main(void);\n"
                                                      "int main(void) { printf(\"%d\\n\", wf_tile_line_main()); return 0; }\n",
                                                      lh);
                                                fclose(lh);

                                                static const uint32_t targets[3] = { 4096u, 24576u, 49152u };
                                                static const char* const opaths[3] = {
                                                    "wf_test_tile_line_4k.o",
                                                    "wf_test_tile_line_24k.o",
                                                    "wf_test_tile_line_48k.o",
                                                };
                                                for (uint32_t ti = 0u; ti < 3u; ti += 1u)
                                                {
                                                    if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
                                                    {
                                                        result = 1;
                                                        done = true;
                                                        break;
                                                    }
                                                    eng.tile_target = targets[ti];
                                                    if (!wf_read_source_into_slab(&eng, "wf_test_tile_line.c") ||
                                                        !wf_compile_memory(&eng, false) ||
                                                        !wf_write_elf_file(&eng, opaths[ti]))
                                                    {
                                                        fprintf(stderr, "tile_line compile failed at target=%u: %s\n",
                                                                targets[ti], eng.fail_reason != NULL ? eng.fail_reason : "io");
                                                        wf_engine_destroy(&eng);
                                                        result = 1;
                                                        done = true;
                                                        break;
                                                    }
                                                    wf_engine_destroy(&eng);
                                                }
                                                if (!done)
                                                {
                                                    const int lrc = system(
                                                        "cmp wf_test_tile_line_4k.o wf_test_tile_line_24k.o && "
                                                        "cmp wf_test_tile_line_24k.o wf_test_tile_line_48k.o && "
                                                        "clang -O2 wf_test_tile_line.c wf_test_tile_line_harness.c -o wf_line_ref && "
                                                        "clang -O2 wf_test_tile_line_4k.o wf_test_tile_line_harness.c -o wf_line_got && "
                                                        "r1=$(./wf_line_ref) && r2=$(./wf_line_got) && "
                                                        "echo \"wf_tile_line_main: clang=$r1 wavefront=$r2 (4k==24k==48k bit-identical)\" && test \"$r1\" = \"$r2\"");
                                                    if (lrc != 0)
                                                    {
                                                        fprintf(stderr, "FAIL: tile-straddling __LINE__ invariance check failed\n");
                                                        result = 1;
                                                        done = true;
                                                    }
                                                }
                                            }
                                        }
                                    }
                                    if (!done)
                                    {
                                        // Test 4 (#4961): a signed exponent without a '.' (`1e-3f`, musl's `0x1p-120f`) is one literal, so a conditional
                                        // expression around it keeps its ':' arm; long double meets float and double operands, conditional arms and array
                                        // elements; a conditional's scalar arm is converted to a long double or __int128 result. Every result's bits must
                                        // equal clang -O0's.
                                        {
                                            static const char fl_src[] =
                                                "static float wf_fl_erf(int s) { return s ? 2 - 0x1p-120f : 0x1p-120f*0x1p-120f; }\n"
                                                "static float wf_fl_sum(void) { return 1e-3f*2 + 0x1p-3f + 0x1p+3f + 1E-3F; }\n"
                                                "static double wf_fl_dbl(int s, double d) { return s ? d*1e-3 : d+1e+3; }\n"
                                                "static long double wf_fl_split(long double x, long double* y) { y[0] = x * 0.5; y[1] = x * 0x1p-2f; return x + 1.0; }\n"
                                                "static long double wf_fl_comb(long double hi, long double lo, int k) { return hi * 10 + lo + k; }\n"
                                                "static long double wf_fl_ld(long double x, int s) {\n"
                                                "    long double y[2];\n"
                                                "    long double r = wf_fl_split(x, y);\n"
                                                "    long double t = s == 0 ? x*0x1p-120f : x+0x1p120f;\n"
                                                "    if (x < 0.785398163397448309616) r += 1;\n"
                                                "    return r + wf_fl_comb(y[0], y[1], s) - (s ? t * 0x1p-100f : -t);\n"
                                                "}\n"
                                                "static const long double wf_fl_half = 0.5L;\n"
                                                "static long double wf_fl_glob(void) { return wf_fl_half + 0x1p-3f; }\n"
                                                "static long double wf_fl_mixed(int s, double d, long double x) { return s ? d : x; }\n"
                                                "static __int128 wf_fl_i128(int s, __int128 a) { return s ? 5 : a; }\n"
                                                "void wf_test_floats(float* f, double* d, long double* ld, __int128* q) {\n"
                                                "    f[0] = wf_fl_erf(0);\n"
                                                "    f[1] = wf_fl_erf(1);\n"
                                                "    f[2] = wf_fl_sum();\n"
                                                "    d[0] = wf_fl_dbl(0, 2.5);\n"
                                                "    d[1] = wf_fl_dbl(1, 2.5);\n"
                                                "    ld[0] = wf_fl_ld(0.5L, 0);\n"
                                                "    ld[1] = wf_fl_ld(3.25L, 1);\n"
                                                "    ld[2] = wf_fl_ld(-7.0L, 0);\n"
                                                "    ld[3] = wf_fl_mixed(1, 1.5, 2.25L);\n"
                                                "    ld[4] = wf_fl_mixed(0, 1.5, 2.25L);\n"
                                                "    ld[5] = wf_fl_glob();\n"
                                                "    q[0] = wf_fl_i128(1, (__int128)3 << 100);\n"
                                                "    q[1] = wf_fl_i128(0, (__int128)3 << 100);\n"
                                                "}\n";
                                            static const char fl_harness[] =
                                                "#include <stdio.h>\n"
                                                "#include <string.h>\n"
                                                "void wf_test_floats(float* f, double* d, long double* ld, __int128* q);\n"
                                                "int main(void) {\n"
                                                "    float f[3]; double d[2]; long double ld[6]; __int128 q[2];\n"
                                                "    unsigned char b[16];\n"
                                                "    wf_test_floats(f, d, ld, q);\n"
                                                "    for (int i = 0; i < 3; i += 1) { unsigned u; memcpy(&u, &f[i], 4); printf(\"%08x \", u); }\n"
                                                "    for (int i = 0; i < 2; i += 1) { unsigned long long u; memcpy(&u, &d[i], 8); printf(\"%016llx \", u); }\n"
                                                "    for (int i = 0; i < 6; i += 1) { memcpy(b, &ld[i], 10); for (int j = 9; j >= 0; j -= 1) printf(\"%02x\", b[j]); printf(\" \"); }\n"
                                                "    for (int i = 0; i < 2; i += 1) printf(\"%016llx%016llx \", (unsigned long long)((unsigned __int128)q[i] >> 64), (unsigned long long)q[i]);\n"
                                                "    printf(\"\\n\");\n"
                                                "    return 0;\n"
                                                "}\n";
                                            FILE* ff = fopen("wf_test_floats.c", "wb");
                                            if (ff == NULL)
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                            else
                                            {
                                                fwrite(fl_src, 1u, sizeof(fl_src) - 1u, ff);
                                                fclose(ff);
                                                ff = fopen("wf_test_floats_harness.c", "wb");
                                                if (ff == NULL)
                                                {
                                                    result = 1;
                                                    done = true;
                                                }
                                                else
                                                {
                                                    fwrite(fl_harness, 1u, sizeof(fl_harness) - 1u, ff);
                                                    fclose(ff);

                                                    if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
                                                    {
                                                        result = 1;
                                                        done = true;
                                                    }
                                                    else
                                                    {
                                                        if (!wf_read_source_into_slab(&eng, "wf_test_floats.c") ||
                                                            !wf_compile_memory(&eng, false) ||
                                                            !wf_write_elf_file(&eng, "wf_test_floats.o"))
                                                        {
                                                            fprintf(stderr, "floats compile failed: %s\n", eng.fail_reason != NULL ? eng.fail_reason : "io");
                                                            wf_engine_destroy(&eng);
                                                            result = 1;
                                                            done = true;
                                                        }
                                                        else
                                                        {
                                                            wf_engine_destroy(&eng);
                                                            const int frc = system(
                                                                "clang -O0 -c wf_test_floats.c -o wf_test_floats_ref.o && "
                                                                "clang -O0 wf_test_floats_ref.o wf_test_floats_harness.c -o wf_floats_ref && "
                                                                "clang -O0 wf_test_floats.o wf_test_floats_harness.c -o wf_floats_got && "
                                                                "r1=$(./wf_floats_ref) && r2=$(./wf_floats_got) && "
                                                                "echo \"wf_test_floats: clang -O0=$r1\" && echo \"wf_test_floats: wavefront=$r2\" && test \"$r1\" = \"$r2\"");
                                                            if (frc != 0)
                                                            {
                                                                fprintf(stderr, "FAIL: signed-exponent literals or long double operands differ from clang -O0\n");
                                                                result = 1;
                                                                done = true;
                                                            }
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                        if (!done)
                                        {
                                            if (!wf_test_name_masks() || !wf_test_pool_label() || !wf_test_line_cache_order())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
                                        if (!done)
                                        {
                                            if (!wf_test_unity_t1m_grow())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
                                        if (!done)
                                        {
                                            if (!wf_test_depth_scan() || !wf_test_qualified_type_tables())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
#if BUSTER_WF_ENABLE_TRACE
                                        if (!done)
                                        {
                                            if (!wf_test_decl_phrase_parity())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
#endif
                                        if (!done)
                                        {
                                            if (!wf_test_attr_memo_renumbered())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
                                        if (!done)
                                        {
                                            if (!wf_test_init_notes() || !wf_test_bit_field_words())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
#if BUSTER_WF_ENABLE_TRACE
                                        if (!done)
                                        {
                                            if (!wf_test_literal_relocs() || !wf_test_replaced_values() || !wf_test_reloc_index() || !wf_test_jump_work())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
#endif
                                        if (!done)
                                        {
                                            if (!wf_test_medium_compact_growth() || !wf_test_dense_front_alloc_failures() || !wf_test_atomic_members())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
                                        if (!done)
                                        {
                                            if (!wf_test_medium_pipe_promotion_guard())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
                                        if (!done)
                                        {
                                            if (!wf_test_census_cfg())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
                                        if (!done)
                                        {
                                            if (!wf_test_census_skip() || !wf_test_seed_skip())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
                                        if (!done)
                                        {
                                            if (!wf_test_record_format())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
                                        if (!done)
                                        {
                                            if (!wf_test_c_std_isolation() || !wf_test_predef_reuse_same_ptr() ||
                                                !wf_test_c23_has_embed() || !wf_test_c23_embed())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
                                        if (!done)
                                        {
                                            if (!wf_test_host_tier())
                                            {
                                                result = 1;
                                                done = true;
                                            }
                                        }
                                        if (!done)
                                        {
                                            result = 0;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

// Calibrated 9.51 MB C corpus matching real sqlite3.c's exact density (~1.07 M tokens, ~410 K idents,
// ~2,300 functions, ~1.8 MB .text, ~37% doc comments, ~8% #if 0 inactive blocks, static tables, structs/loops/calls).
static int wf_generate_sqlite_density_corpus(const char* out_path, uint64_t target_bytes)
{
    int result;
    FILE* const f = fopen(out_path, "wb");
    if (f == NULL)
    {
        perror("fopen");
        result = 1;
    }
    else
    {
        fputs("/* Wavefront sqlite3.c-density calibrated 9.51 MB C benchmark corpus */\n"
              "#define WF_MASK_LO 0x3ff\n"
              "#define WF_PAGE_SZ 4096\n"
              "typedef unsigned int u32;\n"
              "typedef long i64;\n"
              "typedef unsigned long u64;\n"
              "struct WfPage {\n"
              "    int id;\n"
              "    int flags;\n"
              "    int count;\n"
              "    int limit;\n"
              "    int* cells;\n"
              "    struct WfPage* next;\n"
              "};\n"
              "typedef struct WfPage WfPage;\n"
              "static int wf_lut[16] = { 3, 7, 11, 17, 23, 29, 31, 37, 41, 43, 47, 53, 59, 61, 67, 71 };\n"
              "int wf_leaf_mix(int a, int b, int c) {\n"
              "    int x = (a ^ b) + (c << 2) - (a & WF_MASK_LO);\n"
              "    if (x < 0) { x = -x + 7; } else { x = x ^ (b >> 1); }\n"
              "    return x + wf_lut[x & 15];\n"
              "}\n\n",
              f);

        uint32_t fn = 0u;
        while ((uint64_t)ftell(f) + 4600u < target_bytes)
        {
            // Realistic SQLite-style banner + file/function doc comments (~38% of bytes).
            fprintf(f,
                    "/******************************************************************************\n"
                    "** B-tree pager & VDBE cell evaluator module #%u.\n"
                    "**\n"
                    "** This routine inspects an in-memory B-tree page descriptor, verifies bounds\n"
                    "** against the active schema transaction limit, folds cell payload values\n"
                    "** through deterministic bitwise mixing stages, and updates the page checksum\n"
                    "** flags in place. All pointer dereferences and integer wraparound operations\n"
                    "** follow exact SysV x86-64 ABI semantics so differential execution against\n"
                    "** Clang verifies every single emitted instruction byte-for-byte.\n"
                    "**\n"
                    "** Implementation notes:\n"
                    "**   1. Cell offsets are masked into the static lookup window to guarantee\n"
                    "**      in-bounds array reads across arbitrary page sizes.\n"
                    "**   2. Branch polarity matches typical SQLite VDBE opcode dispatch trees\n"
                    "**      with nested if/else-if guards and loop-carried accumulators.\n"
                    "**   3. Static transition tables mirror SQLite's parser/tokenizer tables.\n"
                    "**   4. Inactive #if 0 diagnostic blocks mirror SQLite's SQLITE_DEBUG blocks.\n"
                    "**\n"
                    "** Preconditions: pg != 0, pg->cells != 0, n >= 0, n <= pg->limit.\n"
                    "** Postconditions: returns deterministic 32-bit mixed checksum of visited\n"
                    "** entries and updates pg->flags with folded parity bits for verification.\n"
                    "******************************************************************************/\n",
                    fn);

            if ((fn & 1u) == 0u)
            {
                fprintf(f,
                        "#if 0\n"
                        "/* Inactive SQLITE_DEBUG verification block #%u (skipped by Stage 1 #if 0 warp) */\n"
                        "static int wf_debug_trace_%u(WfPage* pDebug, int iLine, int nCheck) {\n"
                        "    int rc = pDebug->id + pDebug->flags + iLine * 17 + nCheck;\n"
                        "    if (rc < 0) { rc = -rc; }\n"
                        "    return rc ^ 0x55aa55aa;\n"
                        "}\n"
                        "#endif\n",
                        fn, fn);
            }

            const uint32_t k0 = (fn * 7u + 3u) & 31u;
            const uint32_t k1 = (fn * 13u + 5u) & 63u;
            const uint32_t k2 = (fn * 17u + 1u) & 15u;
            fprintf(f,
                    "static int wf_table_%u[16] = {\n"
                    "    %u, %u, %u, %u, %u, %u, %u, %u,\n"
                    "    %u, %u, %u, %u, %u, %u, %u, %u\n"
                    "};\n"
                    "int wf_fn_%u(WfPage* pPage, int nCell, int iSeed) {\n"
                    "    int iAcc = iSeed + pPage->id * %u - pPage->flags;\n"
                    "    int nLim = pPage->count;\n"
                    "    int iIdx = 0;\n"
                    "    int iStep = %u;\n"
                    "    if (nCell < nLim) { nLim = nCell; }\n"
                    "    while (iIdx < nLim) {\n"
                    "        int iVal = pPage->cells[iIdx];\n"
                    "        int iTmp = ((iVal + iAcc) ^ (iIdx * %u + %u)) + wf_table_%u[iIdx & 15];\n"
                    "        if ((iTmp & 3) == 0) {\n"
                    "            iAcc = iAcc + (iTmp >> 1) - (iVal & WF_MASK_LO);\n"
                    "        } else if ((iTmp & 3) == 1) {\n"
                    "            iAcc = (iAcc ^ iTmp) + ((iVal << 2) - iIdx);\n"
                    "        } else {\n"
                    "            iAcc = iAcc - (iTmp & 255) + (iVal + iStep);\n"
                    "        }\n"
                    "        if (iAcc > 1000000) { iAcc -= 500000; }\n"
                    "        iIdx += 1;\n"
                    "    }\n"
                    "    for (int j = 0; j < 4; j += 1) {\n"
                    "        int m = wf_lut[(j + %u) & 15];\n"
                    "        iAcc = (iAcc + m) ^ ((iAcc >> 3) + j * %u);\n"
                    "    }\n"
                    "    int iExtra = wf_leaf_mix(iAcc, nLim, pPage->limit + %u);\n"
                    "    pPage->flags = (pPage->flags ^ iExtra) & 0x7fffffff;\n"
                    "    return iAcc + iExtra;\n"
                    "}\n\n",
                    fn,
                    (fn + 1u) & 255u, (fn + 5u) & 255u, (fn + 9u) & 255u, (fn + 13u) & 255u,
                    (fn + 17u) & 255u, (fn + 21u) & 255u, (fn + 25u) & 255u, (fn + 29u) & 255u,
                    (fn + 33u) & 255u, (fn + 37u) & 255u, (fn + 41u) & 255u, (fn + 45u) & 255u,
                    (fn + 49u) & 255u, (fn + 53u) & 255u, (fn + 57u) & 255u, (fn + 61u) & 255u,
                    fn,
                    k0 + 1u,
                    k2 + 1u,
                    k2 + 3u, k1 + 1u, fn,
                    k2,
                    k0 + 5u,
                    k1);
            fn += 1u;
        }

        fputs("int wf_corpus_verify(void) {\n"
              "    int buf[16];\n"
              "    for (int i = 0; i < 16; i += 1) { buf[i] = i * 37 + 19; }\n"
              "    WfPage pg;\n"
              "    pg.id = 42;\n"
              "    pg.flags = 7;\n"
              "    pg.count = 16;\n"
              "    pg.limit = 16;\n"
              "    pg.cells = buf;\n"
              "    pg.next = &pg;\n"
              "    int sum = 0;\n",
              f);
        for (uint32_t i = 0u; i < 16u && i < fn; i += 1u)
        {
            fprintf(f, "    sum = sum ^ wf_fn_%u(&pg, 16, sum + %u);\n", i, i + 1u);
        }
        if (fn > 20u)
        {
            for (uint32_t i = fn - 4u; i < fn; i += 1u)
            {
                fprintf(f, "    sum = sum + wf_fn_%u(&pg, 12, sum);\n", i);
            }
        }
        fputs("    return sum + pg.flags;\n}\n", f);
        const long final_sz = ftell(f);
        fclose(f);
        printf("generated sqlite-density %s: %ld bytes (%.2f MB), %u functions\n", out_path, final_sz, (double)final_sz / 1e6, fn + 2u);
        result = 0;
    }
    return result;
}

// Calibrated 9.51 MB C corpus matching real sqlite3.c's EXACT measured codegen density:
//   real sqlite3.c (clang -O0 -c): 9,507,037 B src -> 2,601 funcs, ~716 K active tokens, 1,111,708 B .text!
static int wf_generate_sqlite_exact_corpus(const char* out_path, uint64_t target_bytes)
{
    int result;
    FILE* const f = fopen(out_path, "wb");
    if (f == NULL)
    {
        perror("fopen");
        result = 1;
    }
    else
    {
        fputs("/* Wavefront exact sqlite3.c-measured 9.51 MB C corpus (~2600 funcs, ~716K active toks, ~1.11 MB .text) */\n"
              "#define WF_MASK_LO 0x3ff\n"
              "#define WF_PAGE_SZ 4096\n"
              "typedef unsigned int u32;\n"
              "typedef long i64;\n"
              "typedef unsigned long u64;\n"
              "struct WfPage {\n"
              "    int id;\n"
              "    int flags;\n"
              "    int count;\n"
              "    int limit;\n"
              "    int* cells;\n"
              "    struct WfPage* next;\n"
              "};\n"
              "typedef struct WfPage WfPage;\n"
              "static int wf_lut[16] = { 3, 7, 11, 17, 23, 29, 31, 37, 41, 43, 47, 53, 59, 61, 67, 71 };\n"
              "int wf_leaf_mix(int a, int b, int c) {\n"
              "    int x = (a ^ b) + (c << 2) - (a & WF_MASK_LO);\n"
              "    if (x < 0) { x = -x + 7; } else { x = x ^ (b >> 1); }\n"
              "    return x + wf_lut[x & 15];\n"
              "}\n\n",
              f);

        uint32_t fn = 0u;
        while ((uint64_t)ftell(f) + 4600u < target_bytes)
        {
            // ~1.70 KB SQLite-style comment banner (~46% of file, matching sqlite3.c's 3.5-4.0 MB comments/banners).
            fprintf(f,
                    "/******************************************************************************\n"
                    "** SQLite B-tree Pager / VDBE Cell Evaluation Helper #%u.\n"
                    "**\n"
                    "** Inspects the active in-memory B-tree page descriptor, checks payload limits\n"
                    "** against the current transaction page budget, mixes visited cell words with\n"
                    "** deterministic integer wraparound, and records updated checksum flag bits.\n"
                    "**\n"
                    "** Architecture notes:\n"
                    "**   1. Cell reads are masked into the bounded lookup window to preserve exact\n"
                    "**      SysV x86-64 ABI parity against Clang -O2 differential execution.\n"
                    "**   2. Branch polarity and local-variable register live ranges mirror SQLite's\n"
                    "**      VDBE opcode handlers, pager cache validation, and journal checkpoints.\n"
                    "**   3. Inactive #if 0 diagnostic/platform blocks match SQLite's SQLITE_DEBUG,\n"
                    "**      SQLITE_OS_WIN, SQLITE_OMIT_*, and SQLITE_ENABLE_FTS conditional blocks.\n"
                    "**   4. Static integer lookup tables match SQLite's parser action, keyword hash,\n"
                    "**      character class, and VDBE opcode property tables.\n"
                    "**\n"
                    "** Preconditions: pPage != 0, pPage->cells != 0, nCell >= 0, nCell <= limit.\n"
                    "** Postconditions: returns mixed 32-bit checksum and updates pPage->flags.\n"
                    "** Invariants: page header bytes and linked list next pointers remain unchanged.\n"
                    "******************************************************************************/\n",
                    fn);

            // ~880 B inactive #if 0 block (~24% of file, matching sqlite3.c's ~1.5-2.0 MB inactive #ifdef code).
            fprintf(f,
                    "#if 0\n"
                    "/* Inactive SQLITE_DEBUG / platform-specific diagnostic block #%u */\n"
                    "static int wf_sqlite_debug_verify_%u(WfPage* pDbg, int iLine, int nBudget) {\n"
                    "    int rc = pDbg->id + pDbg->flags + iLine * 17 + nBudget;\n"
                    "    for (int d = 0; d < 8; d += 1) {\n"
                    "        rc = (rc ^ (d * 31 + 7)) + pDbg->cells[d & 7];\n"
                    "    }\n"
                    "    if (rc < 0) { rc = -rc + 19; }\n"
                    "    int chk = (rc >> 2) ^ (pDbg->count * 13 + pDbg->limit);\n"
                    "    if ((chk & 7) == 3) { rc = rc + chk; }\n"
                    "    return rc ^ 0x55aa55aa;\n"
                    "}\n"
                    "#endif\n",
                    fn, fn);

            const uint32_t k0 = (fn * 7u + 3u) & 31u;
            const uint32_t k1 = (fn * 13u + 5u) & 63u;
            const uint32_t k2 = (fn * 17u + 1u) & 15u;
            // ~1.07 KB active C code (~225 active tokens, ~425 B .text per function -> ~2,600 funcs, ~1.11 MB .text!).
            fprintf(f,
                    "static int wf_table_%u[16] = { %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u };\n"
                    "int wf_fn_%u(WfPage* pPage, int nCell, int iSeed) {\n"
                    "    int iAcc = iSeed + pPage->id * %u - pPage->flags;\n"
                    "    int nLim = pPage->count;\n"
                    "    int iIdx = 0;\n"
                    "    if (nCell < nLim) { nLim = nCell; }\n"
                    "    while (iIdx < nLim) {\n"
                    "        int iVal = pPage->cells[iIdx];\n"
                    "        int iTmp = (iVal + iAcc) ^ wf_table_%u[iIdx & 15];\n"
                    "        if ((iTmp & 1) == 0) {\n"
                    "            iAcc = iAcc + (iTmp >> 1) - (iVal & WF_MASK_LO);\n"
                    "        } else {\n"
                    "            iAcc = (iAcc ^ iTmp) + (iVal + %u);\n"
                    "        }\n"
                    "        iIdx += 1;\n"
                    "    }\n"
                    "    int iExtra = wf_leaf_mix(iAcc, nLim, pPage->limit + %u);\n"
                    "    pPage->flags = (pPage->flags ^ iExtra) & 0x7fffffff;\n"
                    "    return iAcc + iExtra;\n"
                    "}\n\n",
                    fn,
                    (fn + 1u) & 255u, (fn + 5u) & 255u, (fn + 9u) & 255u, (fn + 13u) & 255u,
                    (fn + 17u) & 255u, (fn + 21u) & 255u, (fn + 25u) & 255u, (fn + 29u) & 255u,
                    (fn + 33u) & 255u, (fn + 37u) & 255u, (fn + 41u) & 255u, (fn + 45u) & 255u,
                    (fn + 49u) & 255u, (fn + 53u) & 255u, (fn + 57u) & 255u, (fn + 61u) & 255u,
                    fn,
                    k0 + 1u,
                    fn,
                    k2 + 1u,
                    k1);
            fn += 1u;
        }

        fputs("int wf_corpus_verify(void) {\n"
              "    int buf[16];\n"
              "    for (int i = 0; i < 16; i += 1) { buf[i] = i * 37 + 19; }\n"
              "    WfPage pg;\n"
              "    pg.id = 42;\n"
              "    pg.flags = 7;\n"
              "    pg.count = 16;\n"
              "    pg.limit = 16;\n"
              "    pg.cells = buf;\n"
              "    pg.next = &pg;\n"
              "    int sum = 0;\n",
              f);
        for (uint32_t i = 0u; i < 16u && i < fn; i += 1u)
        {
            fprintf(f, "    sum = sum ^ wf_fn_%u(&pg, 16, sum + %u);\n", i, i + 1u);
        }
        if (fn > 20u)
        {
            for (uint32_t i = fn - 4u; i < fn; i += 1u)
            {
                fprintf(f, "    sum = sum + wf_fn_%u(&pg, 12, sum);\n", i);
            }
        }
        fputs("    return sum + pg.flags;\n}\n", f);
        const long final_sz = ftell(f);
        fclose(f);
        printf("generated sqlite-exact %s: %ld bytes (%.2f MB), %u functions\n", out_path, final_sz, (double)final_sz / 1e6, fn + 2u);
        result = 0;
    }
    return result;
}

// True 1.00x real-sqlite3.c calibrated 9.51 MB C corpus matching ALL measured sqlite3.c dimensions:
//   9,507,037 B src, ~2,601 funcs, ~650 K active tokens, ~252 K idents, ~1.11 MB .text,
//   ~31 K /* comments, ~9.5 K "..." strings, ~3.7 K 'c' chars, ~12.5 K # directives (oracle-verified vs clang -O2!).
static int wf_generate_sqlite_1x_corpus(const char* out_path, uint64_t target_bytes)
{
    int result;
    FILE* const f = fopen(out_path, "wb");
    if (f == NULL)
    {
        perror("fopen");
        result = 1;
    }
    else
    {
        fputs("/* Wavefront 1.00x real-sqlite3.c calibrated 9.51 MB C corpus */\n"
              "#define WF_MASK_LO 0x3ff\n"
              "#define WF_PAGE_SZ 4096\n"
              "#define WF_ENABLE_CORE 1\n"
              "typedef unsigned int u32;\n"
              "typedef long i64;\n"
              "typedef unsigned long u64;\n"
              "struct WfPage {\n"
              "    int id;\n"
              "    int flags;\n"
              "    int count;\n"
              "    int limit;\n"
              "    int* cells;\n"
              "    struct WfPage* next;\n"
              "};\n"
              "typedef struct WfPage WfPage;\n"
              "static int wf_lut[16] = { 3, 7, 11, 17, 23, 29, 31, 37, 41, 43, 47, 53, 59, 61, 67, 71 };\n"
              "int wf_leaf_mix(int a, int b, int c, const char* s0, const char* s1, const char* s2) {\n"
              "    int x = (a ^ b) + (c << 2) - (a & WF_MASK_LO);\n"
              "    int h = (int)s0[0] + (int)s1[1] + (int)s2[2];\n"
              "    if (x < 0) { x = -x + 7; } else { x = x ^ (b >> 1); }\n"
              "    return x + h + wf_lut[x & 15];\n"
              "}\n\n",
              f);

        uint32_t fn = 0u;
        while ((uint64_t)ftell(f) + 4600u < target_bytes)
        {
            // ~14 separate /* ... */ comments per unit (~36 K comments across 2,600 units, ~2.5 KB comments/unit).
            fprintf(f,
                    "/* ============================================================================ */\n"
                    "/* SQLite B-tree Pager / VDBE Cell Evaluation Helper #%u                         */\n"
                    "/* Inspects in-memory B-tree page descriptor and checks payload budget limits.  */\n"
                    "/* Combines visited cell words using deterministic 32-bit bitwise mixing.       */\n"
                    "/* Preserves SysV x86-64 ABI semantics for Clang -O2 differential verification. */\n"
                    "/* Note 1: Cell reads are masked into the bounded static lookup window.         */\n"
                    "/* Note 2: Branch polarity mirrors SQLite VDBE opcode dispatch trees.           */\n"
                    "/* Note 3: Conditional #ifdef/#if blocks match SQLITE_DEBUG & SQLITE_OMIT_*.    */\n"
                    "/* Note 4: Static tables mirror SQLite parser action and character tables.      */\n"
                    "/* Note 5: String literals and character constants match SQLite error/SQL tags. */\n"
                    "/* Note 6: Preprocessor macros match SQLite numeric limits and feature flags.   */\n"
                    "/* Note 7: Page cache pins and write-ahead log checkpoints stay deterministic.  */\n"
                    "/* Note 8: Overflow cell chains respect configured page-size alignment rules.   */\n"
                    "/* Note 9: B-tree cursor movement preserves key ordering across leaf splits.    */\n"
                    "/* Note 10: Journal rollback headers validate page checksums before commit.     */\n"
                    "/* Preconditions: pPage != 0, pPage->cells != 0, nCell >= 0, nCell <= limit.    */\n"
                    "/* Postconditions: returns mixed 32-bit checksum and updates pPage->flags.      */\n"
                    "/* Invariants: page header bytes and linked list next pointers stay intact.     */\n",
                    fn);

            // ~5 preprocessor directives per unit (~13 K directives across 2,600 units) + ~1.7 KB inactive code.
            fprintf(f,
                    "#define WF_K_%u %u\n",
                    fn, (fn * 7u + 3u) & 31u);
            if ((fn & 1u) == 0u)
            {
                fprintf(f, "#define WF_TAG_%u\n", fn);
            }
            fprintf(f,
                    "#ifdef WF_UNDEF_DBG_%u\n"
                    "/* Inactive SQLITE_DEBUG / SQLITE_OS_WIN diagnostic block #%u (skipped by Stage 1 warp) */\n"
                    "static int wf_sqlite_dbg_%u(WfPage* pDbg, int iLine, int nBudget) {\n"
                    "    int rc = pDbg->id + pDbg->flags + iLine * 17 + nBudget;\n"
                    "    for (int d = 0; d < 8; d += 1) {\n"
                    "        rc = (rc ^ (d * 31 + 7)) + pDbg->cells[d & 7];\n"
                    "    }\n"
                    "    if (rc < 0) { rc = -rc + 19; }\n"
                    "    int chk = (rc >> 2) ^ (pDbg->count * 13 + pDbg->limit);\n"
                    "    if ((chk & 7) == 3) { rc = rc + chk; }\n"
                    "    if ((chk & 15) == 7) { rc = (rc ^ 0x1234) + pDbg->limit; }\n"
                    "    for (int e = 0; e < 4; e += 1) {\n"
                    "        rc = (rc + pDbg->cells[(e + 3) & 7]) ^ (e * 19 + 5);\n"
                    "    }\n"
                    "    return rc ^ 0x55aa55aa;\n"
                    "}\n"
                    "static int wf_sqlite_dbg_check_%u(WfPage* pPage, int iPageNo, int iFlags) {\n"
                    "    int h = pPage->id * 37 + iPageNo * 13 + iFlags;\n"
                    "    if (h < 0) { h = -h; }\n"
                    "    if ((iFlags & 3) == 1) { h = (h ^ pPage->count) + iPageNo; }\n"
                    "    if ((iFlags & 7) == 5) { h = (h + pPage->limit) ^ 0x33cc33cc; }\n"
                    "    return h ^ pPage->flags;\n"
                    "}\n"
                    "static int wf_sqlite_dbg_trace_%u(WfPage* pPage, int iDepth) {\n"
                    "    return (pPage->id ^ iDepth) + pPage->count * 5 - pPage->flags;\n"
                    "}\n"
                    "#endif\n",
                    fn, fn, fn, fn, fn);
            if ((fn & 3u) == 0u)
            {
                fprintf(f,
                        "#if WF_ENABLE_CORE\n"
                        "#ifndef WF_OMIT_EXTRA_%u\n"
                        "#endif\n"
                        "#else\n"
                        "static int wf_omit_stub_%u(int x) { return x + 1; }\n"
                        "#endif\n",
                        fn, fn);
            }

            const uint32_t k1 = (fn * 13u + 5u) & 63u;
            const uint32_t k2 = (fn * 17u + 1u) & 15u;
            const char ch0 = (char)('A' + (fn % 26u));
            const char ch1 = (char)('a' + ((fn * 3u) % 26u));
            // ~225 active tokens, ~430 B .text, 3 string literals, 2 char literals per function (~2,600 funcs in 9.51 MB).
            fprintf(f,
                    "static int wf_table_%u[16] = { %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u, %u };\n"
                    "int wf_fn_%u(WfPage* pPage, int nCell, int iSeed) {\n"
                    "    int iAcc = iSeed + pPage->id * WF_K_%u - pPage->flags;\n"
                    "    int nLim = pPage->count;\n"
                    "    int iIdx = 0;\n"
                    "    if (nCell < nLim) { nLim = nCell; }\n"
                    "    while (iIdx < nLim) {\n"
                    "        int iVal = pPage->cells[iIdx];\n"
                    "        int iTmp = (iVal + iAcc) ^ wf_table_%u[iIdx & 15];\n"
                    "        if ((iTmp & 1) == 0) {\n"
                    "            iAcc = iAcc + (iTmp >> 1) - (iVal & WF_MASK_LO);\n"
                    "        } else {\n"
                    "            iAcc = (iAcc ^ iTmp) + (iVal + %u);\n"
                    "        }\n"
                    "        iIdx += 1;\n"
                    "    }\n"
                    "    int iExtra = wf_leaf_mix(iAcc + '%c', nLim + '%c', pPage->limit + %u, \"btree_cell\", \"vdbe_step\", \"pager_sync\");\n"
                    "    pPage->flags = (pPage->flags ^ iExtra) & 0x7fffffff;\n"
                    "    return iAcc + iExtra;\n"
                    "}\n\n",
                    fn,
                    (fn + 1u) & 255u, (fn + 5u) & 255u, (fn + 9u) & 255u, (fn + 13u) & 255u,
                    (fn + 17u) & 255u, (fn + 21u) & 255u, (fn + 25u) & 255u, (fn + 29u) & 255u,
                    (fn + 33u) & 255u, (fn + 37u) & 255u, (fn + 41u) & 255u, (fn + 45u) & 255u,
                    (fn + 49u) & 255u, (fn + 53u) & 255u, (fn + 57u) & 255u, (fn + 61u) & 255u,
                    fn,
                    fn,
                    fn,
                    k2 + 1u,
                    ch0, ch1, k1);
            fn += 1u;
        }

        fputs("int wf_corpus_verify(void) {\n"
              "    int buf[16];\n"
              "    for (int i = 0; i < 16; i += 1) { buf[i] = i * 37 + 19; }\n"
              "    WfPage pg;\n"
              "    pg.id = 42;\n"
              "    pg.flags = 7;\n"
              "    pg.count = 16;\n"
              "    pg.limit = 16;\n"
              "    pg.cells = buf;\n"
              "    pg.next = &pg;\n"
              "    int sum = 0;\n",
              f);
        for (uint32_t i = 0u; i < 16u && i < fn; i += 1u)
        {
            fprintf(f, "    sum = sum ^ wf_fn_%u(&pg, 16, sum + %u);\n", i, i + 1u);
        }
        if (fn > 20u)
        {
            for (uint32_t i = fn - 4u; i < fn; i += 1u)
            {
                fprintf(f, "    sum = sum + wf_fn_%u(&pg, 12, sum);\n", i);
            }
        }
        fputs("    return sum + pg.flags;\n}\n", f);
        const long final_sz = ftell(f);
        fclose(f);
        printf("generated sqlite-1x %s: %ld bytes (%.2f MB), %u functions\n", out_path, final_sz, (double)final_sz / 1e6, fn + 2u);
        result = 0;
    }
    return result;
}

static int wf_dump_baked_predefs_cold(const char* out_path)
{
    int result;
    bool done = false;
    if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
    {
        result = 1;
    }
    else
    {
        eng.batch_mode = true;
        if (!eng.pp_base_seeded)
        {
            wf_pp_seed_base_predefines_cold(&eng);
            eng.pp_base_seeded = true;
        }
        wf_pp_materialize_all_lazy_cold(&eng);
        wf_pp_seed_pragma_op_cold(&eng);
        if (wf_bind_sym_kind(eng.binds[BUSTER_WF_AUTO_TYPE_KW_ID]) != WF_SYM_TYPEDEF || eng.ident_count < BUSTER_WF_AUTO_TYPE_KW_ID)
        {
            wf_pp_seed_auto_type_cold(&eng);
        }
        for (uint32_t m = 1u; m <= eng.macro_count; m += 1u)
        {
            if (eng.macros[m].mac_kind == WF_MAC_LAZY)
            {
                fprintf(stderr, "error: unmaterialized lazy macro %u\n", m);
                result = 1;
                done = true;
                break;
            }
        }
        if (!done)
        {
            for (uint32_t t = 0u; t < eng.pp_tok_used; t += 1u)
            {
                if (eng.pp_tok_kind[t] == WF_TOK_STR || eng.pp_tok_kind[t] == WF_TOK_PP_NUMBER)
                {
                    fprintf(stderr, "error: baked predef token %u has src-dependent kind %u\n", t, eng.pp_tok_kind[t]);
                    result = 1;
                    done = true;
                    break;
                }
            }
            if (!done)
            {
                FILE* const fp = fopen(out_path, "wb");
                if (fp == NULL)
                {
                    perror("fopen");
                    result = 1;
                }
                else
                {
                    uint32_t bl_cnt = 0u;
                    for (uint32_t i = 0u; i < 512u; i += 1u)
                    {
                        if (eng.defined_bloom[i] != 0u)
                        {
                            bl_cnt += 1u;
                        }
                    }
                    const uint32_t nid = eng.ident_count + 1u;
                    const uint32_t nmac = eng.macro_count + 1u;
                    const uint32_t nbw = (nid + 63u) >> 6;

                    fprintf(fp, "// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception\n");
                    fprintf(fp, "// Auto-generated by `buster-wf --dump-baked-predefs`; do not hand-edit.\n");
                    fprintf(fp, "#pragma once\n\n");
                    fprintf(fp, "_Static_assert(sizeof(WfMacro) == %zuu, \"baked WfMacro size mismatch\");\n", sizeof(WfMacro));
                    fprintf(fp, "_Static_assert(sizeof(WfStructInfo) == %zuu, \"baked WfStructInfo size mismatch\");\n", sizeof(WfStructInfo));
                    fprintf(fp, "_Static_assert(sizeof(WfArrayInfo) == %zuu, \"baked WfArrayInfo size mismatch\");\n\n", sizeof(WfArrayInfo));

                    fprintf(fp, "#define BUSTER_WF_BAKED_BLOOM_COUNT %uu\n", bl_cnt);
                    fprintf(fp, "#define BUSTER_WF_BAKED_IDENT_COUNT %uu\n", eng.ident_count);
                    fprintf(fp, "#define BUSTER_WF_BAKED_STR_USED %uu\n", eng.str_pool_used);
                    fprintf(fp, "#define BUSTER_WF_BAKED_MACRO_COUNT %uu\n", eng.macro_count);
                    fprintf(fp, "#define BUSTER_WF_BAKED_PP_TOK_USED %uu\n", eng.pp_tok_used);
                    fprintf(fp, "#define BUSTER_WF_BAKED_PP_PARAM_USED %uu\n", eng.pp_param_used);
                    fprintf(fp, "#define BUSTER_WF_BAKED_I64_COUNT %uu\n", eng.i64_count);
                    fprintf(fp, "#define BUSTER_WF_BAKED_F64_COUNT %uu\n", eng.f64_count);
                    fprintf(fp, "#define BUSTER_WF_BAKED_PP_MACRO_GEN %uu\n", eng.pp_macro_gen);
                    fprintf(fp, "#define BUSTER_WF_BAKED_VA_LIST_TYPE 0x%08xu\n", eng.va_list_type);
                    fprintf(fp, "#define BUSTER_WF_BAKED_VA_ARGS_ID %uu\n", eng.va_args_ident_id);
                    fprintf(fp, "#define BUSTER_WF_BAKED_DEFINED_ID %uu\n", eng.defined_ident_id);
                    fprintf(fp, "#define BUSTER_WF_BAKED_HAS_BUILTIN_ID %uu\n", eng.has_builtin_id);
                    fprintf(fp, "#define BUSTER_WF_BAKED_HAS_ATTRIBUTE_ID %uu\n", eng.has_attribute_id);
                    fprintf(fp, "#define BUSTER_WF_BAKED_HAS_FEATURE_ID %uu\n", eng.has_feature_id);
                    fprintf(fp, "#define BUSTER_WF_BAKED_HAS_EXTENSION_ID %uu\n", eng.has_extension_id);
                    fprintf(fp, "#define BUSTER_WF_BAKED_HAS_INCLUDE_ID %uu\n", eng.has_include_id);
                    fprintf(fp, "#define BUSTER_WF_BAKED_HAS_INCLUDE_NEXT_ID %uu\n", eng.has_include_next_id);
                    fprintf(fp, "#define BUSTER_WF_BAKED_LINE_ID %uu\n", eng.line_ident_id);
                    fprintf(fp, "#define BUSTER_WF_BAKED_FILE_ID %uu\n", eng.file_ident_id);
                    fprintf(fp, "#define BUSTER_WF_BAKED_COUNTER_ID %uu\n", eng.counter_ident_id);
                    fprintf(fp, "#define BUSTER_WF_BAKED_DATE_ID %uu\n", eng.date_ident_id);
                    fprintf(fp, "#define BUSTER_WF_BAKED_TIME_ID %uu\n", eng.time_ident_id);
                    fprintf(fp, "#define BUSTER_WF_BAKED_BASE_FILE_ID %uu\n\n", eng.base_file_ident_id);

                    uint16_t id_ht[1024];
                    memset(id_ht, 0, sizeof(id_ht));
                    for (uint32_t id = 1u; id <= eng.ident_count; id += 1u)
                    {
                        const uint8_t* const p = eng.str_pool + eng.ident_str_off[id];
                        const uint32_t len = (uint32_t)eng.ident_str_len[id];
                        const uint32_t hlo = len <= 24u ? wf_hash_24_u32(p, len) : wf_hash_long(p, len);
                        uint32_t slot = hlo & 1023u;
                        while (id_ht[slot] != 0u)
                        {
                            slot = (slot + 1u) & 1023u;
                        }
                        id_ht[slot] = (uint16_t)id;
                    }
                    fprintf(fp, "static const uint16_t wf_baked_id_ht[1024] = {");
                    for (uint32_t i = 0u; i < 1024u; i += 1u)
                    {
                        fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", id_ht[i]);
                    }
                    fprintf(fp, "\n};\n");

                    fprintf(fp, "static const uint16_t wf_baked_bloom_idx[%u] = {", bl_cnt);
                    for (uint32_t i = 0u, k = 0u; i < 512u; i += 1u)
                    {
                        if (eng.defined_bloom[i] != 0u)
                        {
                            fprintf(fp, "%s%uu,", (k++ & 15u) == 0u ? "\n    " : " ", i);
                        }
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint64_t wf_baked_bloom_val[%u] = {", bl_cnt);
                    for (uint32_t i = 0u, k = 0u; i < 512u; i += 1u)
                    {
                        if (eng.defined_bloom[i] != 0u)
                        {
                            fprintf(fp, "%sUINT64_C(0x%016llx),", (k++ & 3u) == 0u ? "\n    " : " ", (unsigned long long)eng.defined_bloom[i]);
                        }
                    }
                    fprintf(fp, "\n};\n");

                    fprintf(fp, "static const uint8_t wf_baked_str_pool[%u] = {", eng.str_pool_used);
                    for (uint32_t i = 0u; i < eng.str_pool_used; i += 1u)
                    {
                        fprintf(fp, "%s0x%02xu,", (i & 15u) == 0u ? "\n    " : " ", eng.str_pool[i]);
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint32_t wf_baked_ident_str_off[%u] = {", nid);
                    for (uint32_t i = 0u; i < nid; i += 1u)
                    {
                        fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", eng.ident_str_off[i]);
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint16_t wf_baked_ident_str_len[%u] = {", nid);
                    for (uint32_t i = 0u; i < nid; i += 1u)
                    {
                        fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", eng.ident_str_len[i]);
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint64_t wf_baked_binds[%u] = {", nid);
                    for (uint32_t i = 0u; i < nid; i += 1u)
                    {
                        fprintf(fp, "%sUINT64_C(0x%016llx),", (i & 3u) == 0u ? "\n    " : " ", (unsigned long long)eng.binds[i]);
                    }
                    fprintf(fp, "\n};\n");
                    const uint32_t mac_bytes = nmac * (uint32_t)sizeof(WfMacro);
                    const uint8_t* const mac_raw = (const uint8_t*)eng.macros;
                    fprintf(fp, "static const uint8_t wf_baked_macros_raw[%u] __attribute__((aligned(8))) = {", mac_bytes);
                    for (uint32_t i = 0u; i < mac_bytes; i += 1u)
                    {
                        fprintf(fp, "%s0x%02xu,", (i & 15u) == 0u ? "\n    " : " ", mac_raw[i]);
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint64_t wf_baked_macro_def_hash[%u] = {", nmac);
                    for (uint32_t i = 0u; i < nmac; i += 1u)
                    {
                        fprintf(fp, "%sUINT64_C(0x%016llx),", (i & 3u) == 0u ? "\n    " : " ", (unsigned long long)eng.macro_def_hash[i]);
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint32_t wf_baked_macro_of_ident[%u] = {", nid);
                    for (uint32_t i = 0u; i < nid; i += 1u)
                    {
                        fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", eng.macro_of_ident[i]);
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint64_t wf_baked_is_macro_bits[%u] = {", nbw);
                    for (uint32_t i = 0u; i < nbw; i += 1u)
                    {
                        fprintf(fp, "%sUINT64_C(0x%016llx),", (i & 3u) == 0u ? "\n    " : " ", (unsigned long long)eng.is_macro_bits[i]);
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint64_t wf_baked_is_defined_bits[%u] = {", nbw);
                    for (uint32_t i = 0u; i < nbw; i += 1u)
                    {
                        fprintf(fp, "%sUINT64_C(0x%016llx),", (i & 3u) == 0u ? "\n    " : " ", (unsigned long long)eng.is_defined_bits[i]);
                    }
                    fprintf(fp, "\n};\n");

                    const uint32_t ntok = eng.pp_tok_used > 0u ? eng.pp_tok_used : 1u;
                    fprintf(fp, "static const uint8_t wf_baked_pp_tok_kind[%u] = {", ntok);
                    for (uint32_t i = 0u; i < ntok; i += 1u)
                    {
                        fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", i < eng.pp_tok_used ? eng.pp_tok_kind[i] : 0u);
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint8_t wf_baked_pp_tok_len[%u] = {", ntok);
                    for (uint32_t i = 0u; i < ntok; i += 1u)
                    {
                        fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", i < eng.pp_tok_used ? eng.pp_tok_len[i] : 0u);
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint8_t wf_baked_pp_tok_flags[%u] = {", ntok);
                    for (uint32_t i = 0u; i < ntok; i += 1u)
                    {
                        fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", i < eng.pp_tok_used ? eng.pp_tok_flags[i] : 0u);
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint32_t wf_baked_pp_tok_data[%u] = {", ntok);
                    for (uint32_t i = 0u; i < ntok; i += 1u)
                    {
                        fprintf(fp, "%s0x%08xu,", (i & 7u) == 0u ? "\n    " : " ", i < eng.pp_tok_used ? eng.pp_tok_data[i] : 0u);
                    }
                    fprintf(fp, "\n};\n");

                    const uint32_t np = eng.pp_param_used > 0u ? eng.pp_param_used : 1u;
                    fprintf(fp, "static const uint32_t wf_baked_pp_param_ids[%u] = {", np);
                    for (uint32_t i = 0u; i < np; i += 1u)
                    {
                        fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", i < eng.pp_param_used ? eng.pp_param_ids[i] : 0u);
                    }
                    fprintf(fp, "\n};\n");

                    const uint32_t ni64 = eng.i64_count > 0u ? eng.i64_count : 1u;
                    fprintf(fp, "static const uint64_t wf_baked_i64_pool[%u] = {", ni64);
                    for (uint32_t i = 0u; i < ni64; i += 1u)
                    {
                        fprintf(fp, "%sUINT64_C(0x%016llx),", (i & 3u) == 0u ? "\n    " : " ", (unsigned long long)(i < eng.i64_count ? eng.i64_pool[i] : 0u));
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint32_t wf_baked_i64_type[%u] = {", ni64);
                    for (uint32_t i = 0u; i < ni64; i += 1u)
                    {
                        fprintf(fp, "%s0x%08xu,", (i & 7u) == 0u ? "\n    " : " ", i < eng.i64_count ? eng.i64_type[i] : 0u);
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint8_t wf_baked_i64_is_ll[%u] = {", ni64);
                    for (uint32_t i = 0u; i < ni64; i += 1u)
                    {
                        fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", i < eng.i64_count ? eng.i64_is_ll[i] : 0u);
                    }
                    fprintf(fp, "\n};\n");

                    const uint32_t nf64 = eng.f64_count > 0u ? eng.f64_count : 1u;
                    fprintf(fp, "static const uint64_t wf_baked_f64_pool[%u] = {", nf64);
                    for (uint32_t i = 0u; i < nf64; i += 1u)
                    {
                        fprintf(fp, "%sUINT64_C(0x%016llx),", (i & 3u) == 0u ? "\n    " : " ", (unsigned long long)(i < eng.f64_count ? eng.f64_pool[i] : 0u));
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint8_t wf_baked_f64_kind[%u] = {", nf64);
                    for (uint32_t i = 0u; i < nf64; i += 1u)
                    {
                        fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", i < eng.f64_count ? eng.f64_kind[i] : 0u);
                    }
                    fprintf(fp, "\n};\n");
                    fprintf(fp, "static const uint16_t wf_baked_f64_ld_hi[%u] = {", nf64);
                    for (uint32_t i = 0u; i < nf64; i += 1u)
                    {
                        fprintf(fp, "%s0x%04xu,", (i & 7u) == 0u ? "\n    " : " ", i < eng.f64_count ? eng.f64_ld_hi[i] : 0u);
                    }
                    fprintf(fp, "\n};\n");

                    const uint8_t* const s1 = (const uint8_t*)&eng.structs[1];
                    fprintf(fp, "static const uint8_t wf_baked_struct1_raw[%zu] __attribute__((aligned(8))) = {", sizeof(WfStructInfo));
                    for (size_t i = 0u; i < sizeof(WfStructInfo); i += 1u)
                    {
                        fprintf(fp, "%s0x%02xu,", (i & 15u) == 0u ? "\n    " : " ", s1[i]);
                    }
                    fprintf(fp, "\n};\n");
                    const uint8_t* const a1 = (const uint8_t*)&eng.arr_info[1];
                    fprintf(fp, "static const uint8_t wf_baked_arr1_raw[%zu] __attribute__((aligned(8))) = {", sizeof(WfArrayInfo));
                    for (size_t i = 0u; i < sizeof(WfArrayInfo); i += 1u)
                    {
                        fprintf(fp, "%s0x%02xu,", (i & 15u) == 0u ? "\n    " : " ", a1[i]);
                    }
                    fprintf(fp, "\n};\n");
                    fclose(fp);
                    printf("dumped baked predefs: idents=%u macros=%u t1=%u l2=%u bloom=%u str=%uB pp_tok=%u i64=%u f64=%u\n",
                           eng.ident_count, eng.macro_count, eng.t1_used, eng.l2_dirty_count, bl_cnt,
                           eng.str_pool_used, eng.pp_tok_used, eng.i64_count, eng.f64_count);
                    result = 0;
                }
            }
        }
    }
    return result;
}

static const char* const g_wf_stmt_names[WF_CSTMT_COUNT] = {
    "expr", "decl", "if", "else", "while", "for", "do", "switch", "case",
    "return", "break", "continue", "goto", "label", "block", "empty", "asm", "other",
};
static const char* const g_wf_form_names[WF_CFORM_COUNT] = {
    "IMM", "HOME", "FRAME", "GLOBAL", "MEM", "TEMP", "NONE", "COLD",
};
static const char* const g_wf_ty_names[WF_CTY_COUNT] = {
    "i8", "u8", "i16", "u16", "i32", "u32", "i64", "u64",
    "ptr", "f32", "f64", "struct", "i128", "ldouble", "vec", "void/other",
};
static const char* const g_wf_mac_names[WF_CMAC_COUNT] = {
    "empty", "single", "obj_plain", "obj_flat", "func_empty", "func_wrap_empty",
    "func_1p_burst", "func_d1b", "func_d2_plain", "func_d2_flat7", "func_d2_flat8",
    "func_d2_paste9", "dynamic", "slow_prosser", "hdr_replay",
};
static const char* const g_wf_dir_names[WF_CDIR_COUNT] = {
    "include", "include_next", "define", "undef", "if", "ifdef",
    "ifndef", "elif", "else", "endif", "pragma", "other",
};
static const char* const g_wf_skip_names[WF_CSKIP_COUNT] = {
    "file_semi", "file_extension", "file_static_assert", "file_pragma_pack",
    "file_bad_type", "file_unparsed_decl", "file_decl_tail", "file_typedef_stall",
    "stmt_semi", "stmt_assert_void0", "stmt_extension", "stmt_static_assert",
    "stmt_pragma_pack", "stmt_expr_stall",
    "local_bad_type", "local_decl_stall", "local_typedef_stall",
    "struct_semi", "struct_bad_type", "struct_member_stall", "struct_nested_stall", "enum_stall",
    "kr_param_stall", "call_arg_stall",
    "extension_tok", "attr_tok", "asm_tok",
    "init_excess_array", "init_excess_struct", "init_excess_scalar", "init_local_stall", "init_global_stall",
};
static const char* const g_wf_ev_names[WF_REV_COUNT] = {
    "leaf", "binop", "unary", "assign", "call", "member", "index", "cast",
    "sc_and", "sc_or", "ternary", "if", "else", "while", "for", "for_step",
    "do", "switch", "case", "return", "break", "continue", "goto", "label",
    "decl", "block_end", "cold",
};
static const char* const g_wf_stage_names[WF_STG_COUNT] = {
    "READ", "LEX", "INTERN", "PP", "STRUCT", "FILE_SCOPE", "FUNC_BODY", "ENCODE", "ELF_WRITE",
};

static void wf_print_census_report(const WfCensus* c)
{
    const double body_pct = c->toks_expanded > 0u ? (100.0 * (double)c->toks_func_body / (double)c->toks_expanded) : 0.0;
    const double fs_pct = c->toks_expanded > 0u ? (100.0 * (double)c->toks_file_scope / (double)c->toks_expanded) : 0.0;
    const double le64_pct = c->stmt_all_toks > 0u ? (100.0 * (double)c->stmt_le64_toks / (double)c->stmt_all_toks) : 0.0;
    const double cold_pct = c->rec_total > 0u ? (100.0 * (double)c->rec_cold / (double)c->rec_total) : 0.0;

    printf("=== WAVEFRONT M0 CENSUS ===\n");
    printf("summary: units=%llu src_bytes=%llu expanded_toks=%llu file_scope_toks=%llu (%.1f%%) func_body_toks=%llu (%.1f%%) funcs=%llu\n",
           (unsigned long long)c->units, (unsigned long long)c->src_bytes,
           (unsigned long long)c->toks_expanded,
           (unsigned long long)c->toks_file_scope, fs_pct,
           (unsigned long long)c->toks_func_body, body_pct,
           (unsigned long long)c->funcs_total);
    printf("fn_len_hist (<=32,<=64,<=128,<=256,<=512,<=1024,<=4096,>4096): %llu %llu %llu %llu %llu %llu %llu %llu\n",
           (unsigned long long)c->fn_len_hist[0], (unsigned long long)c->fn_len_hist[1],
           (unsigned long long)c->fn_len_hist[2], (unsigned long long)c->fn_len_hist[3],
           (unsigned long long)c->fn_len_hist[4], (unsigned long long)c->fn_len_hist[5],
           (unsigned long long)c->fn_len_hist[6], (unsigned long long)c->fn_len_hist[7]);

    printf("1. statements (slice_le64_toks=%llu/%llu = %.1f%%, slice_le64_cnt=%llu):\n",
           (unsigned long long)c->stmt_le64_toks, (unsigned long long)c->stmt_all_toks, le64_pct,
           (unsigned long long)c->stmt_le64_count);
    printf("   len_hist (1..4,5..8,9..16,17..32,33..64,65..128,129..256,257+): %llu %llu %llu %llu %llu %llu %llu %llu\n",
           (unsigned long long)c->stmt_len_hist[0], (unsigned long long)c->stmt_len_hist[1],
           (unsigned long long)c->stmt_len_hist[2], (unsigned long long)c->stmt_len_hist[3],
           (unsigned long long)c->stmt_len_hist[4], (unsigned long long)c->stmt_len_hist[5],
           (unsigned long long)c->stmt_len_hist[6], (unsigned long long)c->stmt_len_hist[7]);
    printf("   by_kind:");
    for (uint32_t i = 0u; i < WF_CSTMT_COUNT; i += 1u)
    {
        if (c->stmt_by_kind[i] != 0u)
        {
            printf(" %s=%llu", g_wf_stmt_names[i], (unsigned long long)c->stmt_by_kind[i]);
        }
    }
    printf("\n");

    printf("2. records: total=%llu cold=%llu (%.2f%%)\n   by_ev:",
           (unsigned long long)c->rec_total, (unsigned long long)c->rec_cold, cold_pct);
    for (uint32_t i = 0u; i < WF_REV_COUNT; i += 1u)
    {
        if (c->rec_by_ev[i] != 0u)
        {
            printf(" %s=%llu", g_wf_ev_names[i], (unsigned long long)c->rec_by_ev[i]);
        }
    }
    printf("\n   by_ty:");
    for (uint32_t i = 0u; i < WF_CTY_COUNT; i += 1u)
    {
        if (c->rec_by_ty[i] != 0u)
        {
            printf(" %s=%llu", g_wf_ty_names[i], (unsigned long long)c->rec_by_ty[i]);
        }
    }
    printf("\n   top_forms (lhs x rhs):");
    for (uint32_t lf = 0u; lf < WF_CFORM_COUNT; lf += 1u)
    {
        for (uint32_t rf = 0u; rf < WF_CFORM_COUNT; rf += 1u)
        {
            if (c->rec_by_forms[lf][rf] != 0u)
            {
                printf(" %s/%s=%llu", g_wf_form_names[lf], g_wf_form_names[rf], (unsigned long long)c->rec_by_forms[lf][rf]);
            }
        }
    }
    printf("\n");

    printf("3. calls: direct=%llu indirect=%llu sret=%llu arity[0..6,7+]=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
           (unsigned long long)c->call_direct, (unsigned long long)c->call_indirect, (unsigned long long)c->call_sret,
           (unsigned long long)c->call_by_arity[0], (unsigned long long)c->call_by_arity[1],
           (unsigned long long)c->call_by_arity[2], (unsigned long long)c->call_by_arity[3],
           (unsigned long long)c->call_by_arity[4], (unsigned long long)c->call_by_arity[5],
           (unsigned long long)c->call_by_arity[6], (unsigned long long)c->call_by_arity[7]);
    printf("   arg_forms:");
    for (uint32_t i = 0u; i < WF_CFORM_COUNT; i += 1u)
    {
        if (c->call_arg_forms[i] != 0u)
        {
            printf(" %s=%llu", g_wf_form_names[i], (unsigned long long)c->call_arg_forms[i]);
        }
    }
    printf("\n");

    printf("4. members: dot=%llu arrow=%llu bf_load=%llu bf_store=%llu off0=%llu disp8=%llu disp32=%llu\n",
           (unsigned long long)c->memb_dot, (unsigned long long)c->memb_arrow,
           (unsigned long long)c->memb_bf_load, (unsigned long long)c->memb_bf_store,
           (unsigned long long)c->memb_off_zero, (unsigned long long)c->memb_off_disp8,
           (unsigned long long)c->memb_off_disp32);

    uint64_t mac_tot = 0u;
    for (uint32_t i = 0u; i < WF_CMAC_COUNT; i += 1u)
    {
        mac_tot += c->mac_stops[i];
    }
    printf("5. macros: total_stops=%llu toks_out=%llu\n   by_plan:",
           (unsigned long long)mac_tot, (unsigned long long)c->mac_toks_out);
    for (uint32_t i = 0u; i < WF_CMAC_COUNT; i += 1u)
    {
        if (c->mac_stops[i] != 0u)
        {
            printf(" %s=%llu", g_wf_mac_names[i], (unsigned long long)c->mac_stops[i]);
        }
    }
    printf("\n");

    uint64_t dir_tot = 0u;
    for (uint32_t i = 0u; i < WF_CDIR_COUNT; i += 1u)
    {
        dir_tot += c->dir_lines[i];
    }
    printf("6. directives: total=%llu skip_bytes=%llu skip_lines=%llu\n   by_kind:",
           (unsigned long long)dir_tot, (unsigned long long)c->skip_group_bytes, (unsigned long long)c->skip_group_lines);
    for (uint32_t i = 0u; i < WF_CDIR_COUNT; i += 1u)
    {
        if (c->dir_lines[i] != 0u)
        {
            printf(" %s=%llu", g_wf_dir_names[i], (unsigned long long)c->dir_lines[i]);
        }
    }
    printf("\n");

    printf("7. file_scope: fn_decl=%llu fn_def=%llu fn_used=%llu var_decl=%llu var_def=%llu var_used=%llu struct_decl=%llu struct_def=%llu typedef_decl=%llu enum_const=%llu\n",
           (unsigned long long)c->fs_fn_decl, (unsigned long long)c->fs_fn_def, (unsigned long long)c->fs_fn_used,
           (unsigned long long)c->fs_var_decl, (unsigned long long)c->fs_var_def, (unsigned long long)c->fs_var_used,
           (unsigned long long)c->fs_struct_decl, (unsigned long long)c->fs_struct_def,
           (unsigned long long)c->fs_typedef_decl, (unsigned long long)c->fs_enum_const);

    printf("8. locals: total=%llu home=%llu frame=%llu shadow=%llu params=%llu hist(0,1..5,6..10,11..20,21..50,51..100,101..256,257+)=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n",
           (unsigned long long)c->locals_total, (unsigned long long)c->locals_home,
           (unsigned long long)c->locals_frame, (unsigned long long)c->locals_shadow,
           (unsigned long long)c->params_total,
           (unsigned long long)c->fn_locals_hist[0], (unsigned long long)c->fn_locals_hist[1],
           (unsigned long long)c->fn_locals_hist[2], (unsigned long long)c->fn_locals_hist[3],
           (unsigned long long)c->fn_locals_hist[4], (unsigned long long)c->fn_locals_hist[5],
           (unsigned long long)c->fn_locals_hist[6], (unsigned long long)c->fn_locals_hist[7]);

    printf("9. idioms: stmt_expr=%llu comp_lit=%llu switch=%llu case_range=%llu goto=%llu comp_goto=%llu asm=%llu va_arg=%llu i128=%llu ldouble=%llu vec=%llu static_local=%llu local_type=%llu atomic=%llu bf_assign=%llu\n",
           (unsigned long long)c->idiom_stmt_expr, (unsigned long long)c->idiom_comp_lit,
           (unsigned long long)c->idiom_switch, (unsigned long long)c->idiom_case_range,
           (unsigned long long)c->idiom_goto, (unsigned long long)c->idiom_computed_goto,
           (unsigned long long)c->idiom_inline_asm, (unsigned long long)c->idiom_va_arg,
           (unsigned long long)c->idiom_i128, (unsigned long long)c->idiom_ldouble,
           (unsigned long long)c->idiom_vec, (unsigned long long)c->idiom_static_local,
           (unsigned long long)c->idiom_local_type, (unsigned long long)c->idiom_atomic,
           (unsigned long long)c->idiom_bf_assign);
    printf("10. cfg/leaf (#5521 M0.3): funcs=%llu mops=%llu struct_loop=%llu fwd_goto=%llu bwd_goto=%llu (no_struct=%llu) comp_goto=%llu irred=%llu acyclic=%llu unresolved_ind=%llu incomplete=%llu leaf_true=%llu (exp_only_imp=%llu) acyclic_leaf=%llu\n",
           (unsigned long long)c->funcs_total, (unsigned long long)c->fn_total_mops,
           (unsigned long long)c->fn_with_struct_loop, (unsigned long long)c->fn_with_fwd_goto,
           (unsigned long long)c->fn_with_bwd_goto, (unsigned long long)c->fn_bwd_goto_no_struct_loop,
           (unsigned long long)c->fn_with_computed_goto, (unsigned long long)c->fn_irreducible_goto_duff,
           (unsigned long long)c->fn_acyclic, (unsigned long long)c->fn_cfg_unresolved_ind,
           (unsigned long long)c->fn_cfg_incomplete, (unsigned long long)c->fn_leaf_true,
           (unsigned long long)c->fn_leaf_explicit_only, (unsigned long long)c->fn_acyclic_leaf);

    uint64_t skip_toks = 0u;
    uint64_t skip_hits = 0u;
    for (uint32_t i = 0u; i < WF_CSKIP_COUNT; i += 1u)
    {
        skip_toks += c->skip_toks[i];
        skip_hits += c->skip_hits[i];
    }
    printf("11. skip census (#5715 C3): total_toks=%llu total_hits=%llu\n   by_arm:",
           (unsigned long long)skip_toks, (unsigned long long)skip_hits);
    for (uint32_t i = 0u; i < WF_CSKIP_COUNT; i += 1u)
    {
        if (c->skip_toks[i] != 0u)
        {
            printf(" %s=%llu", g_wf_skip_names[i], (unsigned long long)c->skip_toks[i]);
        }
    }
    printf("\n");
}

static bool wf_write_census_json(const WfCensus* c, const char* path)
{
    bool result;
    FILE* const fp = fopen(path, "wb");
    if (fp == NULL)
    {
        result = false;
    }
    else
    {
        fprintf(fp, "{\n");
        fprintf(fp, "  \"units\": %llu, \"src_bytes\": %llu, \"toks_expanded\": %llu, \"toks_file_scope\": %llu, \"toks_func_body\": %llu, \"funcs_total\": %llu,\n",
                (unsigned long long)c->units, (unsigned long long)c->src_bytes,
                (unsigned long long)c->toks_expanded, (unsigned long long)c->toks_file_scope,
                (unsigned long long)c->toks_func_body, (unsigned long long)c->funcs_total);
        fprintf(fp, "  \"fn_len_hist\": [%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu],\n",
                (unsigned long long)c->fn_len_hist[0], (unsigned long long)c->fn_len_hist[1],
                (unsigned long long)c->fn_len_hist[2], (unsigned long long)c->fn_len_hist[3],
                (unsigned long long)c->fn_len_hist[4], (unsigned long long)c->fn_len_hist[5],
                (unsigned long long)c->fn_len_hist[6], (unsigned long long)c->fn_len_hist[7]);
        fprintf(fp, "  \"stmt_le64_count\": %llu, \"stmt_le64_toks\": %llu, \"stmt_all_toks\": %llu,\n",
                (unsigned long long)c->stmt_le64_count, (unsigned long long)c->stmt_le64_toks, (unsigned long long)c->stmt_all_toks);
        fprintf(fp, "  \"stmt_len_hist\": [%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu],\n",
                (unsigned long long)c->stmt_len_hist[0], (unsigned long long)c->stmt_len_hist[1],
                (unsigned long long)c->stmt_len_hist[2], (unsigned long long)c->stmt_len_hist[3],
                (unsigned long long)c->stmt_len_hist[4], (unsigned long long)c->stmt_len_hist[5],
                (unsigned long long)c->stmt_len_hist[6], (unsigned long long)c->stmt_len_hist[7]);
        fprintf(fp, "  \"stmt_by_kind\": {");
        for (uint32_t i = 0u; i < WF_CSTMT_COUNT; i += 1u)
        {
            fprintf(fp, "%s\"%s\":%llu", i == 0u ? "" : ",", g_wf_stmt_names[i], (unsigned long long)c->stmt_by_kind[i]);
        }
        fprintf(fp, "},\n");
        fprintf(fp, "  \"rec_total\": %llu, \"rec_cold\": %llu,\n",
                (unsigned long long)c->rec_total, (unsigned long long)c->rec_cold);
        fprintf(fp, "  \"rec_by_ev\": {");
        for (uint32_t i = 0u; i < WF_REV_COUNT; i += 1u)
        {
            fprintf(fp, "%s\"%s\":%llu", i == 0u ? "" : ",", g_wf_ev_names[i], (unsigned long long)c->rec_by_ev[i]);
        }
        fprintf(fp, "},\n  \"rec_by_ty\": {");
        for (uint32_t i = 0u; i < WF_CTY_COUNT; i += 1u)
        {
            fprintf(fp, "%s\"%s\":%llu", i == 0u ? "" : ",", g_wf_ty_names[i], (unsigned long long)c->rec_by_ty[i]);
        }
        fprintf(fp, "},\n  \"rec_by_forms\": {");
        bool first_f = true;
        for (uint32_t lf = 0u; lf < WF_CFORM_COUNT; lf += 1u)
        {
            for (uint32_t rf = 0u; rf < WF_CFORM_COUNT; rf += 1u)
            {
                if (c->rec_by_forms[lf][rf] != 0u)
                {
                    fprintf(fp, "%s\"%s/%s\":%llu", first_f ? "" : ",", g_wf_form_names[lf], g_wf_form_names[rf],
                            (unsigned long long)c->rec_by_forms[lf][rf]);
                    first_f = false;
                }
            }
        }
        fprintf(fp, "},\n  \"rec_by_tok_op\": {");
        bool first_op = true;
        for (uint32_t op = 0u; op < 160u; op += 1u)
        {
            if (c->rec_by_tok_op[op] != 0u)
            {
                fprintf(fp, "%s\"%u\":%llu", first_op ? "" : ",", op, (unsigned long long)c->rec_by_tok_op[op]);
                first_op = false;
            }
        }
        fprintf(fp, "},\n");
        fprintf(fp, "  \"calls\": {\"direct\":%llu,\"indirect\":%llu,\"sret\":%llu,\"arity\":[%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu],\"arg_forms\":{",
                (unsigned long long)c->call_direct, (unsigned long long)c->call_indirect, (unsigned long long)c->call_sret,
                (unsigned long long)c->call_by_arity[0], (unsigned long long)c->call_by_arity[1],
                (unsigned long long)c->call_by_arity[2], (unsigned long long)c->call_by_arity[3],
                (unsigned long long)c->call_by_arity[4], (unsigned long long)c->call_by_arity[5],
                (unsigned long long)c->call_by_arity[6], (unsigned long long)c->call_by_arity[7]);
        for (uint32_t i = 0u; i < WF_CFORM_COUNT; i += 1u)
        {
            fprintf(fp, "%s\"%s\":%llu", i == 0u ? "" : ",", g_wf_form_names[i], (unsigned long long)c->call_arg_forms[i]);
        }
        fprintf(fp, "}},\n");
        fprintf(fp, "  \"members\": {\"dot\":%llu,\"arrow\":%llu,\"bf_load\":%llu,\"bf_store\":%llu,\"off0\":%llu,\"disp8\":%llu,\"disp32\":%llu},\n",
                (unsigned long long)c->memb_dot, (unsigned long long)c->memb_arrow,
                (unsigned long long)c->memb_bf_load, (unsigned long long)c->memb_bf_store,
                (unsigned long long)c->memb_off_zero, (unsigned long long)c->memb_off_disp8, (unsigned long long)c->memb_off_disp32);
        fprintf(fp, "  \"macros\": {\"toks_out\":%llu,\"by_plan\":{", (unsigned long long)c->mac_toks_out);
        for (uint32_t i = 0u; i < WF_CMAC_COUNT; i += 1u)
        {
            fprintf(fp, "%s\"%s\":%llu", i == 0u ? "" : ",", g_wf_mac_names[i], (unsigned long long)c->mac_stops[i]);
        }
        fprintf(fp, "}},\n  \"directives\": {\"skip_bytes\":%llu,\"skip_lines\":%llu,\"by_kind\":{",
                (unsigned long long)c->skip_group_bytes, (unsigned long long)c->skip_group_lines);
        for (uint32_t i = 0u; i < WF_CDIR_COUNT; i += 1u)
        {
            fprintf(fp, "%s\"%s\":%llu", i == 0u ? "" : ",", g_wf_dir_names[i], (unsigned long long)c->dir_lines[i]);
        }
        fprintf(fp, "}},\n");
        fprintf(fp, "  \"file_scope\": {\"fn_decl\":%llu,\"fn_def\":%llu,\"fn_used\":%llu,\"var_decl\":%llu,\"var_def\":%llu,\"var_used\":%llu,\"struct_decl\":%llu,\"struct_def\":%llu,\"typedef_decl\":%llu,\"enum_const\":%llu},\n",
                (unsigned long long)c->fs_fn_decl, (unsigned long long)c->fs_fn_def, (unsigned long long)c->fs_fn_used,
                (unsigned long long)c->fs_var_decl, (unsigned long long)c->fs_var_def, (unsigned long long)c->fs_var_used,
                (unsigned long long)c->fs_struct_decl, (unsigned long long)c->fs_struct_def,
                (unsigned long long)c->fs_typedef_decl, (unsigned long long)c->fs_enum_const);
        fprintf(fp, "  \"locals\": {\"total\":%llu,\"home\":%llu,\"frame\":%llu,\"shadow\":%llu,\"params\":%llu,\"hist\":[%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu]},\n",
                (unsigned long long)c->locals_total, (unsigned long long)c->locals_home,
                (unsigned long long)c->locals_frame, (unsigned long long)c->locals_shadow,
                (unsigned long long)c->params_total,
                (unsigned long long)c->fn_locals_hist[0], (unsigned long long)c->fn_locals_hist[1],
                (unsigned long long)c->fn_locals_hist[2], (unsigned long long)c->fn_locals_hist[3],
                (unsigned long long)c->fn_locals_hist[4], (unsigned long long)c->fn_locals_hist[5],
                (unsigned long long)c->fn_locals_hist[6], (unsigned long long)c->fn_locals_hist[7]);
        fprintf(fp, "  \"idioms\": {\"stmt_expr\":%llu,\"comp_lit\":%llu,\"switch\":%llu,\"case_range\":%llu,\"goto\":%llu,\"comp_goto\":%llu,\"asm\":%llu,\"va_arg\":%llu,\"i128\":%llu,\"ldouble\":%llu,\"vec\":%llu,\"static_local\":%llu,\"local_type\":%llu,\"atomic\":%llu,\"bf_assign\":%llu},\n",
                (unsigned long long)c->idiom_stmt_expr, (unsigned long long)c->idiom_comp_lit,
                (unsigned long long)c->idiom_switch, (unsigned long long)c->idiom_case_range,
                (unsigned long long)c->idiom_goto, (unsigned long long)c->idiom_computed_goto,
                (unsigned long long)c->idiom_inline_asm, (unsigned long long)c->idiom_va_arg,
                (unsigned long long)c->idiom_i128, (unsigned long long)c->idiom_ldouble,
                (unsigned long long)c->idiom_vec, (unsigned long long)c->idiom_static_local,
                (unsigned long long)c->idiom_local_type, (unsigned long long)c->idiom_atomic,
                (unsigned long long)c->idiom_bf_assign);
        fprintf(fp, "  \"cfg_leaf\": {\"mops\":%llu,\"struct_loop\":%llu,\"fwd_goto\":%llu,\"bwd_goto\":%llu,\"bwd_goto_no_struct_loop\":%llu,\"computed_goto\":%llu,\"irreducible_goto_duff\":%llu,\"acyclic\":%llu,\"cfg_unresolved_ind\":%llu,\"cfg_incomplete\":%llu,\"leaf_true\":%llu,\"leaf_explicit_only_with_implicit\":%llu,\"acyclic_leaf\":%llu},\n",
                (unsigned long long)c->fn_total_mops, (unsigned long long)c->fn_with_struct_loop,
                (unsigned long long)c->fn_with_fwd_goto, (unsigned long long)c->fn_with_bwd_goto,
                (unsigned long long)c->fn_bwd_goto_no_struct_loop, (unsigned long long)c->fn_with_computed_goto,
                (unsigned long long)c->fn_irreducible_goto_duff, (unsigned long long)c->fn_acyclic,
                (unsigned long long)c->fn_cfg_unresolved_ind, (unsigned long long)c->fn_cfg_incomplete,
                (unsigned long long)c->fn_leaf_true, (unsigned long long)c->fn_leaf_explicit_only,
                (unsigned long long)c->fn_acyclic_leaf);
        fprintf(fp, "  \"skip_census\": {\"toks\":{");
        for (uint32_t i = 0u; i < WF_CSKIP_COUNT; i += 1u)
        {
            fprintf(fp, "%s\"%s\":%llu", i == 0u ? "" : ",", g_wf_skip_names[i], (unsigned long long)c->skip_toks[i]);
        }
        fprintf(fp, "},\"hits\":{");
        for (uint32_t i = 0u; i < WF_CSKIP_COUNT; i += 1u)
        {
            fprintf(fp, "%s\"%s\":%llu", i == 0u ? "" : ",", g_wf_skip_names[i], (unsigned long long)c->skip_hits[i]);
        }
        fprintf(fp, "}}\n}\n");
        fclose(fp);
        result = true;
    }
    return result;
}

// Writes the C3 skip census as a TSV of arm, tokens and hits: the format a reviewed list is generated from.
static bool wf_write_skip_tsv(const WfCensus* c, const char* path)
{
    bool result;
    FILE* const fp = fopen(path, "wb");
    if (fp == NULL)
    {
        result = false;
    }
    else
    {
        fprintf(fp, "# arm\ttokens\thits\n");
        for (uint32_t i = 0u; i < WF_CSKIP_COUNT; i += 1u)
        {
            fprintf(fp, "%s\t%llu\t%llu\n", g_wf_skip_names[i],
                    (unsigned long long)c->skip_toks[i], (unsigned long long)c->skip_hits[i]);
        }
        result = fclose(fp) == 0;
    }
    return result;
}

static int wf_skip_arm_index(const char* name)
{
    int result = -1;
    for (uint32_t i = 0u; i < WF_CSKIP_COUNT && result < 0; i += 1u)
    {
        result = strcmp(name, g_wf_skip_names[i]) == 0 ? (int)i : -1;
    }
    return result;
}

// Whether a reviewed-list decision is one of the four C3 outcomes.
static bool wf_skip_decision_known(const char* decision)
{
    return strcmp(decision, "inert") == 0 || strcmp(decision, "handled") == 0 ||
           strcmp(decision, "refuse") == 0 || strcmp(decision, "fix") == 0;
}

// Compares the census's tokens per arm against a reviewed TSV (arm<TAB>tokens<TAB>decision<TAB>reason, comments #).
// Every arm must appear exactly once, including arms that took no tokens, so a new skip arm or changed count fails.
static bool wf_check_skip_expect_log(const WfCensus* c, const char* path, FILE* log)
{
    bool result = true;
    bool seen[WF_CSKIP_COUNT];
    memset(seen, 0, sizeof(seen));
    FILE* const fp = fopen(path, "rb");
    if (fp == NULL)
    {
        if (log != NULL)
        {
            fprintf(log, "C3 skip census: cannot open reviewed list %s\n", path);
        }
        result = false;
    }
    else
    {
        char line[4096];
        uint32_t lineno = 0u;
        while (fgets(line, sizeof(line), fp) != NULL)
        {
            lineno += 1u;
            char* p = line;
            while (*p == ' ' || *p == '\t')
            {
                p += 1u;
            }
            if (*p == '\0' || *p == '\n' || *p == '\r' || *p == '#')
            {
                continue;
            }
            char* const tab1 = strchr(p, '\t');
            char* const tab2 = tab1 != NULL ? strchr(tab1 + 1u, '\t') : NULL;
            char* const tab3 = tab2 != NULL ? strchr(tab2 + 1u, '\t') : NULL;
            if (tab1 == NULL || tab2 == NULL || tab3 == NULL)
            {
                if (log != NULL)
                {
                    fprintf(log, "C3 skip census: %s:%u: expected arm<TAB>tokens<TAB>decision<TAB>reason\n", path, lineno);
                }
                result = false;
                continue;
            }
            *tab1 = '\0';
            *tab2 = '\0';
            *tab3 = '\0';
            char* const decision = tab2 + 1u;
            char* const reason = tab3 + 1u;
            size_t rlen = strlen(reason);
            while (rlen > 0u && (reason[rlen - 1u] == '\n' || reason[rlen - 1u] == '\r' ||
                                  reason[rlen - 1u] == ' ' || reason[rlen - 1u] == '\t'))
            {
                reason[--rlen] = '\0';
            }
            if (strchr(reason, '\t') != NULL)
            {
                if (log != NULL)
                {
                    fprintf(log, "C3 skip census: %s:%u: reason of %s holds a tab\n", path, lineno, p);
                }
                result = false;
                continue;
            }
            const int idx = wf_skip_arm_index(p);
            if (idx < 0)
            {
                if (log != NULL)
                {
                    fprintf(log, "C3 skip census: %s:%u: unknown arm %s\n", path, lineno, p);
                }
                result = false;
                continue;
            }
            if (seen[idx])
            {
                if (log != NULL)
                {
                    fprintf(log, "C3 skip census: %s:%u: duplicate arm %s\n", path, lineno, p);
                }
                result = false;
                continue;
            }
            seen[idx] = true;
            if (!wf_skip_decision_known(decision))
            {
                if (log != NULL)
                {
                    fprintf(log, "C3 skip census: %s:%u: arm %s has unknown decision %s\n", path, lineno, p, decision);
                }
                result = false;
                continue;
            }
            if (rlen == 0u)
            {
                if (log != NULL)
                {
                    fprintf(log, "C3 skip census: %s:%u: arm %s has no reason\n", path, lineno, p);
                }
                result = false;
                continue;
            }
            const char* const num = tab1 + 1u;
            char* end = NULL;
            const unsigned long long want = (num[0] >= '0' && num[0] <= '9') ? strtoull(num, &end, 10) : 0u;
            if (num[0] < '0' || num[0] > '9' || end == NULL || *end != '\0')
            {
                if (log != NULL)
                {
                    fprintf(log, "C3 skip census: %s:%u: expected a token count after %s<TAB>\n", path, lineno, p);
                }
                result = false;
                continue;
            }
            if (c->skip_toks[idx] != want)
            {
                if (log != NULL)
                {
                    fprintf(log, "C3 skip census: %s: arm %s tokens=%llu, reviewed list wants %llu\n",
                            path, p, (unsigned long long)c->skip_toks[idx], want);
                }
                result = false;
            }
        }
        if (ferror(fp))
        {
            if (log != NULL)
            {
                fprintf(log, "C3 skip census: error reading %s\n", path);
            }
            result = false;
        }
        fclose(fp);
        for (uint32_t i = 0u; i < WF_CSKIP_COUNT; i += 1u)
        {
            if (!seen[i])
            {
                if (log != NULL)
                {
                    fprintf(log, "C3 skip census: %s does not review arm %s\n", path, g_wf_skip_names[i]);
                }
                result = false;
            }
        }
    }
    return result;
}

static bool wf_check_skip_expect(const WfCensus* c, const char* path)
{
    return wf_check_skip_expect_log(c, path, stderr);
}

// Writes the fixture reviewed list for one expect-check case: 0 valid, 1 wrong tokens, 2 missing arm, 3 duplicate arm,
// 4 unknown arm, 5 unknown decision, 6 empty reason.
static bool wf_test_write_skip_expect(const WfCensus* c, const char* path, uint32_t mode)
{
    bool result = false;
    FILE* const fp = fopen(path, "wb");
    if (fp != NULL)
    {
        for (uint32_t i = 0u; i < WF_CSKIP_COUNT && !ferror(fp); i += 1u)
        {
            if (mode == 2u && i + 1u == WF_CSKIP_COUNT)
            {
                continue;
            }
            const char* const decision = mode == 5u && i == 0u ? "skip" : "inert";
            const char* const reason = mode == 6u && i == 0u ? "" : "unit reviewed list";
            const char* const name = g_wf_skip_names[i];
            const unsigned long long toks = (unsigned long long)c->skip_toks[i] + (mode == 1u && i == 0u ? 1u : 0u);
            fprintf(fp, "%s\t%llu\t%s\t%s\n", name, toks, decision, reason);
        }
        if (mode == 3u)
        {
            fprintf(fp, "%s\t%llu\tinert\tduplicate\n", g_wf_skip_names[0], (unsigned long long)c->skip_toks[0]);
        }
        if (mode == 4u)
        {
            fprintf(fp, "not_an_arm\t0\tinert\tunknown\n");
        }
        result = fclose(fp) == 0;
    }
    return result;
}

static bool wf_test_census_skip_expect(const WfCensus* cen)
{
    bool ok = true;
    char path[] = "/tmp/buster_wf_skip_expect_XXXXXX";
    const int fd = mkstemp(path);
    if (fd < 0)
    {
        fprintf(stderr, "FAIL: wf_test_census_skip_expect mkstemp\n");
        ok = false;
    }
    else
    {
        close(fd);
        for (uint32_t mode = 0u; mode <= 6u; mode += 1u)
        {
            const bool wrote = wf_test_write_skip_expect(cen, path, mode);
            const bool got = wrote && wf_check_skip_expect_log(cen, path, NULL);
            const bool want = mode == 0u;
            if (!wrote || got != want)
            {
                fprintf(stderr, "FAIL: wf_test_census_skip_expect case %u: wrote=%d got=%d want=%d\n",
                        mode, (int)wrote, (int)got, (int)want);
                ok = false;
            }
        }
        (void)unlink(path);
    }
    return ok;
}

typedef struct WfPerfEvSpec WfPerfEvSpec;
struct WfPerfEvSpec
{
    uint32_t type;
    uint64_t config;
    const char* name;
};

static long wf_perf_event_open(struct perf_event_attr* hw, pid_t pid, int cpu, int group_fd, unsigned long flags)
{
    return syscall(__NR_perf_event_open, hw, pid, cpu, group_fd, flags);
}

static bool wf_perf_open_group(WfPerfStages* ps, const WfPerfEvSpec* specs, uint32_t count)
{
    bool result;
    bool done = false;
    memset(ps, 0, sizeof(*ps));
    for (uint32_t i = 0u; i < BUSTER_WF_PERF_MAX_EVENTS; i += 1u)
    {
        ps->fds[i] = -1;
    }
    ps->num_events = count;
    ps->cur_stage = WF_STG_COUNT;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        struct perf_event_attr attr;
        memset(&attr, 0, sizeof(attr));
        attr.size = sizeof(attr);
        attr.type = specs[i].type;
        attr.config = specs[i].config;
        attr.disabled = (i == 0u) ? 1u : 0u;
        attr.exclude_kernel = 1u;
        attr.exclude_hv = 1u;
        attr.read_format = PERF_FORMAT_GROUP | PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
        const int gfd = (i == 0u) ? -1 : ps->fds[0];
        const int fd = (int)wf_perf_event_open(&attr, 0, -1, gfd, 0u);
        if (fd < 0)
        {
            for (uint32_t j = 0u; j < i; j += 1u)
            {
                close(ps->fds[j]);
            }
            ps->fds[0] = -1;
            result = false;
            done = true;
            break;
        }
        ps->fds[i] = fd;
    }
    if (!done)
    {
        ioctl(ps->fds[0], PERF_EVENT_IOC_RESET, PERF_IOC_FLAG_GROUP);
        ioctl(ps->fds[0], PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP);
        uint64_t buf[3u + BUSTER_WF_PERF_MAX_EVENTS];
        const size_t want = (size_t)(3u + count) * sizeof(uint64_t);
        if ((size_t)read(ps->fds[0], buf, want) != want)
        {
            for (uint32_t j = 0u; j < count; j += 1u)
            {
                close(ps->fds[j]);
            }
            ps->fds[0] = -1;
            result = false;
        }
        else
        {
            ps->prev_enabled = buf[1];
            ps->prev_running = buf[2];
            for (uint32_t i = 0u; i < count; i += 1u)
            {
                ps->prev_val[i] = buf[3u + i];
            }
            ps->active = true;
            result = true;
        }
    }
    return result;
}

static void wf_perf_close_group(WfPerfStages* ps)
{
    if (ps->fds[0] >= 0)
    {
        ioctl(ps->fds[0], PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP);
    }
    for (uint32_t i = 0u; i < ps->num_events; i += 1u)
    {
        if (ps->fds[i] >= 0)
        {
            close(ps->fds[i]);
            ps->fds[i] = -1;
        }
    }
    ps->active = false;
}

static int wf_run_perf_stages_cmd(int argc, char** argv)
{
    int result;
    bool done = false;
    if (argc < 5)
    {
        fprintf(stderr, "usage: buster-wf --perf-stages <reps> <in.c> <out.o> [flags...]\n");
        result = 1;
    }
    else
    {
        const uint32_t reps = (uint32_t)strtoul(argv[2], NULL, 10);
        const char* const in_path = argv[3];
        const char* const out_path = argv[4];
        if (reps == 0u)
        {
            result = 1;
        }
        else
        {
            if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
            {
                result = 1;
            }
            else
            {
                for (int i = 5; i < argc; i += 1)
                {
                    const char* const a = argv[i];
                    if (strcmp(a, "--tile-target") == 0 && i + 1 < argc)
                    {
                        eng.tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
                    }
                    else if (strcmp(a, "-nostdinc") == 0)
                    {
                        eng.pp_nostdinc = true;
                    }
                    else if (strncmp(a, "-I", 2u) == 0)
                    {
                        const char* dir = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                        if (dir != NULL && eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
                        {
                            eng.inc_dirs[eng.inc_dir_count++] = dir;
                        }
                    }
                    else if ((strcmp(a, "-isystem") == 0 || strcmp(a, "-iquote") == 0) && i + 1 < argc)
                    {
                        if (eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
                        {
                            eng.inc_dirs[eng.inc_dir_count++] = argv[++i];
                        }
                    }
                    else if (strncmp(a, "-D", 2u) == 0)
                    {
                        const char* def = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                        if (def != NULL && eng.cli_define_count < BUSTER_WF_MAX_CLI_DEFS)
                        {
                            eng.cli_defines[eng.cli_define_count++] = def;
                        }
                    }
                    else if (strncmp(a, "-U", 2u) == 0)
                    {
                        const char* ud = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                        if (ud != NULL && eng.cli_undef_count < 64u)
                        {
                            eng.cli_undefs[eng.cli_undef_count++] = ud;
                        }
                    }
                    else if (strcmp(a, "-include") == 0 && i + 1 < argc)
                    {
                        if (eng.cli_include_count < 16u)
                        {
                            eng.cli_includes[eng.cli_include_count++] = argv[++i];
                        }
                    }
                    else if (strcmp(a, "-ansi") == 0)
                    {
                        eng.pp_c_std = WF_C_STD_90;
                        eng.pp_strict_ansi = true;
                    }
                    else if (strncmp(a, "-std=", 5u) == 0)
                    {
                        (void)wf_cli_lookup_std(a + 5, &eng.pp_c_std, &eng.pp_strict_ansi);
                    }
                }

                // Warmup compile to pre-fault huge-page slab and warm page cache.
                if (!wf_read_source_into_slab(&eng, in_path) || !wf_compile_memory(&eng, false) || !wf_write_elf_file(&eng, out_path))
                {
                    fprintf(stderr, "perf-stages warmup failed: %s\n", eng.fail_reason != NULL ? eng.fail_reason : "io");
                    result = 1;
                }
                else
                {
                    static const WfPerfEvSpec pass_specs[3][4] = {
                        {
                            { PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES, "cycles:u" },
                            { PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS, "instructions:u" },
                            { PERF_TYPE_HARDWARE, PERF_COUNT_HW_BRANCH_INSTRUCTIONS, "branches:u" },
                            { PERF_TYPE_HARDWARE, PERF_COUNT_HW_BRANCH_MISSES, "branch_misses:u" },
                        },
                        {
                            { PERF_TYPE_HW_CACHE, PERF_COUNT_HW_CACHE_L1D | (PERF_COUNT_HW_CACHE_OP_READ << 8) | (PERF_COUNT_HW_CACHE_RESULT_ACCESS << 16), "L1D_loads:u" },
                            { PERF_TYPE_HW_CACHE, PERF_COUNT_HW_CACHE_L1D | (PERF_COUNT_HW_CACHE_OP_READ << 8) | (PERF_COUNT_HW_CACHE_RESULT_MISS << 16), "L1D_misses:u" },
                            { PERF_TYPE_HW_CACHE, PERF_COUNT_HW_CACHE_L1I | (PERF_COUNT_HW_CACHE_OP_READ << 8) | (PERF_COUNT_HW_CACHE_RESULT_MISS << 16), "L1I_misses:u" },
                            { PERF_TYPE_HW_CACHE, PERF_COUNT_HW_CACHE_DTLB | (PERF_COUNT_HW_CACHE_OP_READ << 8) | (PERF_COUNT_HW_CACHE_RESULT_MISS << 16), "dTLB_misses:u" },
                        },
                        {
                            { PERF_TYPE_RAW, UINT64_C(0x20000048f), "op_cache_miss:u" },
                            { PERF_TYPE_RAW, UINT64_C(0x1000001a0), "fe_no_ops:u" },
                            { PERF_TYPE_RAW, UINT64_C(0x100001ea0), "be_stalls:u" },
                            { PERF_TYPE_RAW, UINT64_C(0x0000000c1), "ex_ret_ops:u" },
                        },
                    };

                    // Pass 0: Uninstrumented reference (zero stage switches) with 4 HW events.
                    uint64_t ref_val[4] = { 0 };
                    double ref_run_pct = 0.0;
                    eng.perf_stages = NULL;
                    if (!wf_perf_open_group(&g_perf_stages, pass_specs[0], 4u))
                    {
                        perror("perf_event_open(pass0)");
                        result = 1;
                    }
                    else
                    {
                        const uint64_t t0 = wf_now_ns();
                        for (uint32_t r = 0u; r < reps; r += 1u)
                        {
                            wf_engine_reset_warm(&eng);
                            if (!wf_read_source_into_slab(&eng, in_path) || !wf_compile_memory(&eng, false) || !wf_write_elf_file(&eng, out_path))
                            {
                                wf_perf_close_group(&g_perf_stages);
                                result = 1;
                                done = true;
                                break;
                            }
                        }
                        if (!done)
                        {
                            const uint64_t t1 = wf_now_ns();
                            {
                                uint64_t buf[3u + 4u];
                                if ((size_t)read(g_perf_stages.fds[0], buf, sizeof(buf)) == sizeof(buf))
                                {
                                    const uint64_t en = buf[1] - g_perf_stages.prev_enabled;
                                    const uint64_t rn = buf[2] - g_perf_stages.prev_running;
                                    ref_run_pct = en > 0u ? (100.0 * (double)rn / (double)en) : 100.0;
                                    for (uint32_t i = 0u; i < 4u; i += 1u)
                                    {
                                        ref_val[i] = buf[3u + i] - g_perf_stages.prev_val[i];
                                    }
                                }
                            }
                            wf_perf_close_group(&g_perf_stages);

                            printf("=== PERF-STAGES (%s, %u reps, src=%llu B, toks=%llu, funcs=%llu, mops=%llu) ===\n",
                                   in_path, reps, (unsigned long long)eng.src_len,
                                   (unsigned long long)eng.stats.total_tokens,
                                   (unsigned long long)eng.stats.total_funcs,
                                   (unsigned long long)eng.stats.total_mops);
                            printf("uninstrumented_ref: %.3f ms/iter | cycles=%.3fM insns=%.3fM ipc=%.2f branches=%.3fM bmiss=%.1fK (running=%.2f%%)\n",
                                   (double)(t1 - t0) / (double)reps / 1e6,
                                   (double)ref_val[0] / (double)reps / 1e6,
                                   (double)ref_val[1] / (double)reps / 1e6,
                                   ref_val[0] > 0u ? (double)ref_val[1] / (double)ref_val[0] : 0.0,
                                   (double)ref_val[2] / (double)reps / 1e6,
                                   (double)ref_val[3] / (double)reps / 1e3,
                                   ref_run_pct);
                            if (ref_run_pct < 99.5)
                            {
                                fprintf(stderr, "FAIL: pass0 multiplexed (running=%.2f%% < 99.5%%)\n", ref_run_pct);
                                result = 1;
                            }
                            else
                            {
                                uint64_t vals[3][WF_STG_COUNT][4];
                                double min_run_pct = ref_run_pct;
                                bool pass_ok[3] = { false, false, false };
                                uint64_t transitions = 0u;

                                for (uint32_t p = 0u; !done && p < 3u; p += 1u)
                                {
                                    if (!wf_perf_open_group(&g_perf_stages, pass_specs[p], 4u))
                                    {
                                        fprintf(stderr, "warn: perf pass %u unavailable on this host (errno=%d)\n", p + 1u, errno);
                                        continue;
                                    }
                                    eng.perf_stages = &g_perf_stages;
                                    for (uint32_t r = 0u; r < reps; r += 1u)
                                    {
                                        wf_engine_reset_warm(&eng);
                                        if (!wf_read_source_into_slab(&eng, in_path) || !wf_compile_memory(&eng, false) || !wf_write_elf_file(&eng, out_path))
                                        {
                                            eng.perf_stages = NULL;
                                            wf_perf_close_group(&g_perf_stages);
                                            result = 1;
                                            done = true;
                                            break;
                                        }
                                    }
                                    if (!done)
                                    {
                                        eng.perf_stages = NULL;
                                        transitions = g_perf_stages.transitions / reps;
                                        for (uint32_t s = 0u; s < WF_STG_COUNT; s += 1u)
                                        {
                                            if (g_perf_stages.stage_enabled[s] > 0u)
                                            {
                                                const double rp = 100.0 * (double)g_perf_stages.stage_running[s] / (double)g_perf_stages.stage_enabled[s];
                                                if (rp < min_run_pct)
                                                {
                                                    min_run_pct = rp;
                                                }
                                            }
                                            for (uint32_t e = 0u; e < 4u; e += 1u)
                                            {
                                                vals[p][s][e] = g_perf_stages.stage_val[s][e];
                                            }
                                        }
                                        wf_perf_close_group(&g_perf_stages);
                                        pass_ok[p] = true;
                                    }
                                }
                                if (!done)
                                {
                                    if (!pass_ok[0])
                                    {
                                        fprintf(stderr, "FAIL: pass 1 failed\n");
                                        result = 1;
                                    }
                                    else
                                    {
                                        if (min_run_pct < 99.5)
                                        {
                                            fprintf(stderr, "FAIL: stage counters multiplexed (min_running=%.2f%% < 99.5%%)\n", min_run_pct);
                                            result = 1;
                                        }
                                        else
                                        {
                                            printf("\nPass 1 (HW core, per-iter average, transitions/iter=%llu, min_running=%.2f%%):\n",
                                                   (unsigned long long)transitions, min_run_pct);
                                            printf("%-11s %9s %9s %6s %9s %9s\n", "STAGE", "CYCLES_M", "INSNS_M", "IPC", "BRANCH_M", "BMISS_K");
                                            uint64_t sum0[4] = { 0 };
                                            for (uint32_t s = 0u; s < WF_STG_COUNT; s += 1u)
                                            {
                                                for (uint32_t e = 0u; e < 4u; e += 1u)
                                                {
                                                    sum0[e] += vals[0][s][e];
                                                }
                                                const double cyc = (double)vals[0][s][0] / (double)reps;
                                                const double ins = (double)vals[0][s][1] / (double)reps;
                                                const double br = (double)vals[0][s][2] / (double)reps;
                                                const double bm = (double)vals[0][s][3] / (double)reps;
                                                printf("%-11s %9.3f %9.3f %6.2f %9.3f %9.2f\n",
                                                       g_wf_stage_names[s], cyc / 1e6, ins / 1e6, cyc > 0.0 ? ins / cyc : 0.0, br / 1e6, bm / 1e3);
                                            }
                                            printf("%-11s %9.3f %9.3f %6.2f %9.3f %9.2f\n",
                                                   "SUM_STAGES",
                                                   (double)sum0[0] / (double)reps / 1e6,
                                                   (double)sum0[1] / (double)reps / 1e6,
                                                   sum0[0] > 0u ? (double)sum0[1] / (double)sum0[0] : 0.0,
                                                   (double)sum0[2] / (double)reps / 1e6,
                                                   (double)sum0[3] / (double)reps / 1e3);
                                            const double ovh_pct = ref_val[0] > 0u ? (100.0 * ((double)sum0[0] - (double)ref_val[0]) / (double)ref_val[0]) : 0.0;
                                            printf("stage_sum_vs_uninstr_cycles: %+.2f%%\n", ovh_pct);

                                            if (pass_ok[1])
                                            {
                                                printf("\nPass 2 (L1/TLB caches, per-iter average):\n");
                                                printf("%-11s %9s %9s %9s %9s\n", "STAGE", "L1D_LD_M", "L1D_MS_K", "L1I_MS_K", "DTLB_MS_K");
                                                uint64_t sum1[4] = { 0 };
                                                for (uint32_t s = 0u; s < WF_STG_COUNT; s += 1u)
                                                {
                                                    for (uint32_t e = 0u; e < 4u; e += 1u)
                                                    {
                                                        sum1[e] += vals[1][s][e];
                                                    }
                                                    printf("%-11s %9.3f %9.2f %9.2f %9.2f\n",
                                                           g_wf_stage_names[s],
                                                           (double)vals[1][s][0] / (double)reps / 1e6,
                                                           (double)vals[1][s][1] / (double)reps / 1e3,
                                                           (double)vals[1][s][2] / (double)reps / 1e3,
                                                           (double)vals[1][s][3] / (double)reps / 1e3);
                                                }
                                                printf("%-11s %9.3f %9.2f %9.2f %9.2f\n",
                                                       "SUM_STAGES",
                                                       (double)sum1[0] / (double)reps / 1e6,
                                                       (double)sum1[1] / (double)reps / 1e3,
                                                       (double)sum1[2] / (double)reps / 1e3,
                                                       (double)sum1[3] / (double)reps / 1e3);
                                            }

                                            if (pass_ok[2])
                                            {
                                                printf("\nPass 3 (Zen 5 raw frontend/backend/op-cache, per-iter average):\n");
                                                printf("%-11s %9s %9s %9s %9s\n", "STAGE", "OC_MISS_M", "FE_NOOP_M", "BE_STAL_M", "RETOPS_M");
                                                uint64_t sum2[4] = { 0 };
                                                for (uint32_t s = 0u; s < WF_STG_COUNT; s += 1u)
                                                {
                                                    for (uint32_t e = 0u; e < 4u; e += 1u)
                                                    {
                                                        sum2[e] += vals[2][s][e];
                                                    }
                                                    printf("%-11s %9.3f %9.3f %9.3f %9.3f\n",
                                                           g_wf_stage_names[s],
                                                           (double)vals[2][s][0] / (double)reps / 1e6,
                                                           (double)vals[2][s][1] / (double)reps / 1e6,
                                                           (double)vals[2][s][2] / (double)reps / 1e6,
                                                           (double)vals[2][s][3] / (double)reps / 1e6);
                                                }
                                                printf("%-11s %9.3f %9.3f %9.3f %9.3f\n",
                                                       "SUM_STAGES",
                                                       (double)sum2[0] / (double)reps / 1e6,
                                                       (double)sum2[1] / (double)reps / 1e6,
                                                       (double)sum2[2] / (double)reps / 1e6,
                                                       (double)sum2[3] / (double)reps / 1e6);
                                            }

                                            fflush(stdout);
                                            _exit(0);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// --bench-restore (#4961 M2.6c): checks and times the batch preamble pool (compiler/unit.c).
//
// Compiles the units as a plain batch (pool off) for reference objects, then checks that pooled batches write the
// same objects: a cold pool in the given order, a warm pool in reverse order, a cold pool in a shuffled order, and
// units alternating between plain and pooled. Then diffs the engine struct after a preamble compile against reset
// plus restore, times reset plus restore of the most used entry, and times plain against pooled batches.
// ---------------------------------------------------------------------------
static uint32_t wf_br_compare(const uint8_t* const* ref, const uint32_t* ref_len, uint32_t u, const char* label, const char* path)
{
    uint32_t bad = 0u;
    if (eng.elf_out_size != ref_len[u] || memcmp(eng.elf_out, ref[u], ref_len[u]) != 0)
    {
        bad = 1u;
        fprintf(stderr, "%s: object differs: %s (%u vs %u bytes)\n", label, path, eng.elf_out_size, ref_len[u]);
    }
    return bad;
}

static bool wf_br_batch(const char* const* units, const uint32_t* order, uint32_t n, uint32_t mode, const uint8_t* const* ref,
                        const uint32_t* ref_len, const char* label, uint32_t* bad)
{
    // mode 0: pool off; 1: pool on; 2: alternate, starting with the pool on.
    bool ok = true;
    for (uint32_t k = 0u; ok && k < n; k += 1u)
    {
        const uint32_t u = order[k];
        if (k == 0u || mode == 0u)
        {
            wf_engine_reset_warm(&eng);
        }
        else
        {
            eng.deferred_warm_reset = true;
        }
        eng.pre_pool_off = mode == 0u || (mode == 2u && (k & 1u) != 0u);
        ok = wf_compile_unit_pooled(&eng, units[u], false);
        if (!ok)
        {
            fprintf(stderr, "%s: compile failed on %s: %s\n", label, units[u], eng.fail_reason != NULL ? eng.fail_reason : "?");
        }
        else if (ref != NULL)
        {
            *bad += wf_br_compare(ref, ref_len, u, label, units[u]);
        }
    }
    eng.pre_pool_off = false;
    return ok;
}

static void wf_br_struct_diff(const char* path)
{
    WfPrePool* const pool = eng.pre_pool;
    bool quoted = false;
    uint8_t block[BUSTER_WF_PRE_MAX_BLOCK];
    uint32_t blen = 0u;
    wf_engine_reset_warm(&eng);
    const bool rd = wf_read_source_into_slab(&eng, path);
    const uint32_t skip = rd ? wf_pre_block_scan(eng.src, eng.src_len, block, &blen, &quoted, NULL) : 0u;
    const WfPreEntry* ent = NULL;
    for (uint32_t i = 0u; pool != NULL && skip != 0u && ent == NULL && i < pool->entry_count; i += 1u)
    {
        const WfPreEntry* const e = &pool->entries[i];
        if (e->state == BUSTER_WF_PRE_READY && e->block_len == blen && memcmp(pool->store + e->block_off, block, blen) == 0)
        {
            ent = e;
        }
    }
    if (ent != NULL)
    {
        WfEngine* const s1 = malloc(sizeof(WfEngine));
        WfEngine* const s2 = malloc(sizeof(WfEngine));
        wf_engine_reset_warm(&eng);
        (void)wf_load_source_buf_into_slab(&eng, path, block, blen);
        eng.src_arena_used = BUSTER_WF_PRE_SRC_BASE;
        eng.pre_pool_off = true;
        (void)wf_compile_memory(&eng, false);
        memcpy(s1, &eng, sizeof(WfEngine));
        wf_engine_reset_warm(&eng);
        (void)wf_load_source_buf_into_slab(&eng, path, block, blen);
        wf_pre_restore_cold(&eng, pool, ent, NULL);
        memcpy(s2, &eng, sizeof(WfEngine));
        eng.pre_pool_off = false;
        const uint8_t* const a = (const uint8_t*)s1;
        const uint8_t* const b = (const uint8_t*)s2;
        size_t i = 0u;
        uint32_t ranges = 0u;
        printf("struct diff after a preamble compile against reset+restore (offset:length, sizeof(WfEngine)=%zu):", sizeof(WfEngine));
        while (i < sizeof(WfEngine))
        {
            if (a[i] != b[i])
            {
                size_t j = i;
                size_t last = i;
                while (j < sizeof(WfEngine) && j - last < 8u)
                {
                    if (a[j] != b[j])
                    {
                        last = j;
                    }
                    j += 1u;
                }
                printf(" %zu:%zu", i, last - i + 1u);
                ranges += 1u;
                i = last + 1u;
            }
            else
            {
                i += 1u;
            }
        }
        printf("\nstruct diff: %u ranges\n", ranges);
        free(s1);
        free(s2);
    }
}

// Table names for the record report, by WF_PT_* number.
static const char* const wf_br_table_names[WF_PT_COUNT] = {
    [WF_PT_MACROS] = "macros",
    [WF_PT_MAC_FAST] = "mac_fast",
    [WF_PT_MACRO_DEF_HASH] = "macro_def_hash",
    [WF_PT_MACRO_FLAT_DEP] = "macro_flat_dep",
    [WF_PT_MACRO_IDENT_ID] = "macro_ident_id",
    [WF_PT_MACRO_PDEP] = "macro_pdep",
    [WF_PT_PP_TOK_KIND] = "pp_tok_kind",
    [WF_PT_PP_TOK_LEN] = "pp_tok_len",
    [WF_PT_PP_TOK_FLAGS] = "pp_tok_flags",
    [WF_PT_PP_TOK_DATA] = "pp_tok_data",
    [WF_PT_PP_PARAM_IDS] = "pp_param_ids",
    [WF_PT_PP_HS_POOL] = "pp_hs_pool",
    [WF_PT_PP_FLAT_DEPS] = "pp_flat_deps",
    [WF_PT_PP_PLAN_DEPS] = "pp_plan_deps",
    [WF_PT_I64_POOL] = "i64_pool",
    [WF_PT_I64_TYPE] = "i64_type",
    [WF_PT_I64_IS_LL] = "i64_is_ll",
    [WF_PT_I64_SRC] = "i64_src",
    [WF_PT_ENUM_POOL] = "enum_const_pool",
    [WF_PT_F64_POOL] = "f64_pool",
    [WF_PT_F64_KIND] = "f64_kind",
    [WF_PT_F64_LD_HI] = "f64_ld_hi",
    [WF_PT_F64_SRC] = "f64_src",
    [WF_PT_STRUCTS] = "structs",
    [WF_PT_LAZY_STRUCTS] = "lazy_structs",
    [WF_PT_STRUCT_FIELDS] = "struct_fields",
    [WF_PT_ARR_INFO] = "arr_info",
    [WF_PT_ARR_HT_SLOTS] = "arr_ht_slots",
    [WF_PT_FN_SIGS] = "fn_sigs",
    [WF_PT_FN_SIG_EXT] = "fn_sig_ext",
    [WF_PT_LAZY_PROTOS] = "lazy_protos",
    [WF_PT_LAZY_TOK_K] = "lazy_tok_k",
    [WF_PT_LAZY_TOK_D] = "lazy_tok_d",
    [WF_PT_INL_DEFS] = "inl_defs",
    [WF_PT_INL_PARAM_IDS] = "inl_param_ids",
    [WF_PT_INL_PARAM_TYPES] = "inl_param_types",
    [WF_PT_INL_KIND] = "inl_kind",
    [WF_PT_INL_DATA] = "inl_data",
    [WF_PT_HDR_CACHE] = "hdr_cache",
    [WF_PT_SYM_DIRTY] = "sym_dirty",
    [WF_PT_TAG_DIRTY] = "tag_dirty",
    [WF_PT_SYMS] = "syms",
    [WF_PT_DEFINED_BLOOM] = "defined_bloom",
    [WF_PT_BINDS] = "binds",
    [WF_PT_TY_EXTRA] = "ident_ty_extra",
    [WF_PT_TAG_STRUCT] = "tag_struct_id",
    [WF_PT_SYM_IDX] = "ident_sym_idx",
    [WF_PT_ASM_OFF] = "ident_asm_off",
    [WF_PT_MAC_OF_IDENT] = "macro_of_ident",
    [WF_PT_MAC_VER] = "macro_versions",
    [WF_PT_FN_PROTO] = "fn_proto_idx",
    [WF_PT_IS_MACRO_BITS] = "is_macro_bits",
    [WF_PT_IS_DEFINED_BITS] = "is_defined_bits",
    [WF_PT_PLAN_DEP_BITS] = "plan_dep_bits",
};

typedef struct WfBrField WfBrField;
struct WfBrField
{
    const char* name;
    uint32_t off;
    uint32_t size;
};

// An entry's record bytes: the whole entry, then the payload by record kind, by table (dense and sparse) and by the
// larger engine fields, so that two builds' records can be compared table by table.
static void wf_br_record_bytes(const WfPrePool* pool, const WfPreEntry* ent)
{
    const WfBrField fields[] = {
        {
            .name = "defined_bloom",
            .off = (uint32_t)offsetof(WfEngine, defined_bloom),
            .size = (uint32_t)sizeof(eng.defined_bloom),
        },
        {
            .name = "cond_ran_du_hash",
            .off = (uint32_t)offsetof(WfEngine, cond_ran_du_hash),
            .size = (uint32_t)sizeof(eng.cond_ran_du_hash),
        },
        {
            .name = "cond_ran_du_def_mask",
            .off = (uint32_t)offsetof(WfEngine, cond_ran_du_def_mask),
            .size = (uint32_t)sizeof(eng.cond_ran_du_def_mask),
        },
        {
            .name = "memb_dirty_sets",
            .off = (uint32_t)offsetof(WfEngine, memb_dirty_sets),
            .size = (uint32_t)sizeof(eng.memb_dirty_sets),
        },
        {
            .name = "vec_type_cache",
            .off = (uint32_t)offsetof(WfEngine, vec_type_cache),
            .size = (uint32_t)sizeof(eng.vec_type_cache),
        },
    };
    const uint32_t nfields = (uint32_t)(sizeof(fields) / sizeof(fields[0]));
    uint32_t dense[WF_PT_COUNT] = { 0 };
    uint32_t sparse[WF_PT_COUNT] = { 0 };
    uint32_t by_field[sizeof(fields) / sizeof(fields[0])] = { 0 };
    uint32_t by_kind[8] = { 0 };
    uint32_t records = 0u;
    uint32_t payload = 0u;
    const uint8_t* p = pool->store + ent->snap_off;
    const uint8_t* const end = p + ent->snap_len;
    while (p < end)
    {
        const WfPreRec* const r = (const WfPreRec*)p;
        const uint32_t tab = r->tab < WF_PT_COUNT ? r->tab : 0u;
        if (r->kind == WF_PRE_K_SPARSE)
        {
            sparse[tab] += r->len;
        }
        else if (r->kind == WF_PRE_K_TABLE || r->kind == WF_PRE_K_ARR)
        {
            dense[tab] += r->len;
        }
        else if (r->kind == WF_PRE_K_FIELD)
        {
            for (uint32_t f = 0u; f < nfields; f += 1u)
            {
                if (r->arg >= fields[f].off && r->arg < fields[f].off + fields[f].size)
                {
                    by_field[f] += r->len;
                }
            }
        }
        by_kind[r->kind & 7u] += r->len;
        records += 1u;
        payload += r->len;
        p = (const uint8_t*)(r + 1) + ((r->len + 15u) & ~15u);
    }
    printf("record bytes: %u in %u records, payload %u (tables %u, fields %u, sparse %u, member sets %u, source %u)\n", ent->snap_len, records,
           payload, by_kind[WF_PRE_K_TABLE] + by_kind[WF_PRE_K_ARR], by_kind[WF_PRE_K_FIELD] + by_kind[WF_PRE_K_SCALARS], by_kind[WF_PRE_K_SPARSE],
           by_kind[WF_PRE_K_SET], by_kind[WF_PRE_K_SRC]);
    printf("record tables (dense+sparse payload):");
    for (uint32_t t = 0u; t < WF_PT_COUNT; t += 1u)
    {
        if (dense[t] + sparse[t] != 0u)
        {
            printf(" %s=%u+%u", wf_br_table_names[t] != NULL ? wf_br_table_names[t] : "?", dense[t], sparse[t]);
        }
    }
    printf("\nrecord fields:");
    for (uint32_t f = 0u; f < nfields; f += 1u)
    {
        printf(" %s=%u", fields[f].name, by_field[f]);
    }
    printf("\n");
}

static int wf_bench_restore_cmd(int argc, char** argv)
{
    int result;
    const uint32_t rounds = (uint32_t)strtoul(argv[2], NULL, 10);
    if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
    {
        result = 1;
    }
    else
    {
        static const char* files[4096];
        uint32_t file_count = 0u;
        uint32_t reps = 20u;
        bool after_sep = false;
        bool expect = false;
        uint32_t expect_restored = 0u;
        uint32_t expect_captured = 0u;
        uint32_t expect_refused = 0u;
        for (int i = 3; i < argc; i += 1)
        {
            const char* const a = argv[i];
            if (!after_sep && strcmp(a, "--") == 0)
            {
                after_sep = true;
            }
            else if (after_sep)
            {
                if (file_count < 4096u)
                {
                    files[file_count++] = a;
                }
            }
            else if (strcmp(a, "--reps") == 0 && i + 1 < argc)
            {
                reps = (uint32_t)strtoul(argv[++i], NULL, 10);
            }
            else if (strcmp(a, "--expect") == 0 && i + 1 < argc)
            {
                // restored,captured,refused after the first pooled batch
                expect = sscanf(argv[++i], "%u,%u,%u", &expect_restored, &expect_captured, &expect_refused) == 3;
            }
            else if (strncmp(a, "-I", 2u) == 0)
            {
                const char* dir = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                if (dir != NULL && eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
                {
                    eng.inc_dirs[eng.inc_dir_count++] = dir;
                }
            }
            else if ((strcmp(a, "-isystem") == 0 || strcmp(a, "-iquote") == 0) && i + 1 < argc)
            {
                if (eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
                {
                    eng.inc_dirs[eng.inc_dir_count++] = argv[++i];
                }
            }
            else if (strncmp(a, "-D", 2u) == 0)
            {
                const char* def = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                if (def != NULL && eng.cli_define_count < BUSTER_WF_MAX_CLI_DEFS)
                {
                    eng.cli_defines[eng.cli_define_count++] = def;
                }
            }
            else if (strncmp(a, "-U", 2u) == 0)
            {
                const char* ud = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                if (ud != NULL && eng.cli_undef_count < 64u)
                {
                    eng.cli_undefs[eng.cli_undef_count++] = ud;
                }
            }
            else if (strcmp(a, "-include") == 0 && i + 1 < argc)
            {
                if (eng.cli_include_count < 16u)
                {
                    eng.cli_includes[eng.cli_include_count++] = argv[++i];
                }
            }
            else if (strcmp(a, "-nostdinc") == 0)
            {
                eng.pp_nostdinc = true;
            }
            else if (strcmp(a, "-ansi") == 0)
            {
                eng.pp_c_std = WF_C_STD_90;
                eng.pp_strict_ansi = true;
            }
            else if (strncmp(a, "-std=", 5u) == 0)
            {
                (void)wf_cli_lookup_std(a + 5, &eng.pp_c_std, &eng.pp_strict_ansi);
            }
        }
        if (file_count < 2u || rounds == 0u || reps == 0u)
        {
            fprintf(stderr, "usage: --bench-restore ROUNDS [--reps N] [-I dir] [-D def] ... -- unit.c...\n");
            result = 2;
        }
        else
        {
            eng.batch_mode = true;
            uint32_t* const order = malloc(file_count * sizeof(uint32_t));
            uint8_t** const ref = calloc(file_count, sizeof(uint8_t*));
            uint32_t* const ref_len = calloc(file_count, sizeof(uint32_t));
            for (uint32_t u = 0u; u < file_count; u += 1u)
            {
                order[u] = u;
            }

            // Reference objects: a plain batch.
            bool ok = true;
            for (uint32_t u = 0u; ok && u < file_count; u += 1u)
            {
                if (u != 0u)
                {
                    wf_engine_reset_warm(&eng);
                }
                eng.pre_pool_off = true;
                ok = wf_compile_unit_pooled(&eng, files[u], false);
                if (ok)
                {
                    ref[u] = malloc(eng.elf_out_size);
                    memcpy(ref[u], eng.elf_out, eng.elf_out_size);
                    ref_len[u] = eng.elf_out_size;
                }
                else
                {
                    fprintf(stderr, "reference compile failed on %s: %s\n", files[u], eng.fail_reason != NULL ? eng.fail_reason : "?");
                }
            }
            eng.pre_pool_off = false;
            uint32_t bad = 0u;
            const uint8_t* const* const cref = (const uint8_t* const*)ref;
            if (ok)
            {
                ok = wf_br_batch(files, order, file_count, 1u, cref, ref_len, "pooled, cold, given order", &bad);
                printf("after the first pooled batch: ");
                fflush(stdout);
                wf_pre_pool_report(&eng, stdout);
                const WfPrePool* const p0 = eng.pre_pool;
                if (expect && (p0 == NULL || p0->restored != expect_restored || p0->captured != expect_captured || p0->refused != expect_refused))
                {
                    fprintf(stderr, "expected restored=%u captured=%u refused=%u after the first pooled batch\n", expect_restored, expect_captured,
                            expect_refused);
                    ok = false;
                }
            }
            uint32_t plain_bad = 0u;
            if (ok)
            {
                // The plain path in the same orders, so an order dependence the engine has without the pool reads as such.
                for (uint32_t k = 0u; k < file_count; k += 1u)
                {
                    order[k] = file_count - 1u - k;
                }
                ok = wf_br_batch(files, order, file_count, 0u, cref, ref_len, "plain, reverse order", &plain_bad);
            }
            if (ok)
            {
                for (uint32_t k = 0u; k < file_count; k += 1u)
                {
                    order[k] = file_count - 1u - k;
                }
                ok = wf_br_batch(files, order, file_count, 1u, cref, ref_len, "pooled, warm, reverse order", &bad);
            }
            if (ok)
            {
                uint64_t x = UINT64_C(0x9e3779b97f4a7c15);
                for (uint32_t k = 0u; k < file_count; k += 1u)
                {
                    order[k] = k;
                }
                for (uint32_t k = file_count - 1u; k > 0u; k -= 1u)
                {
                    x ^= x << 13;
                    x ^= x >> 7;
                    x ^= x << 17;
                    const uint32_t j = (uint32_t)(x % (uint64_t)(k + 1u));
                    const uint32_t t = order[k];
                    order[k] = order[j];
                    order[j] = t;
                }
                ok = wf_br_batch(files, order, file_count, 0u, cref, ref_len, "plain, shuffled order", &plain_bad);
                wf_pre_pool_clear_cold(eng.pre_pool);
                ok = ok && wf_br_batch(files, order, file_count, 1u, cref, ref_len, "pooled, cold, shuffled order", &bad);
            }
            if (ok)
            {
                for (uint32_t k = 0u; k < file_count; k += 1u)
                {
                    order[k] = k;
                }
                ok = wf_br_batch(files, order, file_count, 2u, cref, ref_len, "alternating plain and pooled", &bad);
            }
            printf("check: %s, %u object differences over four pooled batches of %u units; %u over two plain batches in the same orders\n",
                   ok ? "all compiled" : "a compile failed", bad, file_count, plain_bad);
            wf_pre_pool_report(&eng, stdout);
            fflush(stdout);
            if (!ok)
            {
                _exit(1);
            }

            wf_br_struct_diff(files[file_count > 1u ? 1u : 0u]);

            // Kernel: reset plus restore of the most used entry.
            const WfPrePool* const pool = eng.pre_pool;
            const WfPreEntry* best = NULL;
            for (uint32_t i = 0u; pool != NULL && i < pool->entry_count; i += 1u)
            {
                const WfPreEntry* const e = &pool->entries[i];
                if (e->state == BUSTER_WF_PRE_READY && (best == NULL || e->hits > best->hits))
                {
                    best = e;
                }
            }
            if (best != NULL)
            {
                uint64_t t0 = wf_now_ns();
                for (uint32_t r = 0u; r < rounds; r += 1u)
                {
                    wf_engine_reset_warm(&eng);
                    wf_pre_restore_cold(&eng, pool, best, NULL);
                }
                uint64_t t1 = wf_now_ns();
                const double ns_rr = (double)(t1 - t0) / (double)rounds;
                wf_engine_reset_warm(&eng);
                t0 = wf_now_ns();
                for (uint32_t r = 0u; r < rounds; r += 1u)
                {
                    wf_engine_reset_warm(&eng);
                }
                t1 = wf_now_ns();
                const double ns_r = (double)(t1 - t0) / (double)rounds;
                printf("kernel (%u rounds, entry with %u hits, %u record bytes): reset+restore %.3f us, reset alone %.3f us\n", rounds, best->hits,
                       best->snap_len, ns_rr / 1e3, ns_r / 1e3);
                wf_br_record_bytes(pool, best);
            }

            // Batches end to end, in process: pool off against pool on (warm pool), interleaved, best of reps.
            for (uint32_t k = 0u; k < file_count; k += 1u)
            {
                order[k] = k;
            }
            uint64_t best_t[2] = { UINT64_MAX, UINT64_MAX };
            uint64_t sum_t[2] = { 0u, 0u };
            for (uint32_t k = 0u; ok && k < reps; k += 1u)
            {
                for (uint32_t arm = 0u; ok && arm < 2u; arm += 1u)
                {
                    const uint32_t pooled = (k + arm) & 1u;
                    const uint64_t b0 = wf_now_ns();
                    ok = wf_br_batch(files, order, file_count, pooled, NULL, NULL, "timed", &bad);
                    const uint64_t b1 = wf_now_ns() - b0;
                    sum_t[pooled] += b1;
                    if (b1 < best_t[pooled])
                    {
                        best_t[pooled] = b1;
                    }
                }
            }
            printf("batch of %u units (%u reps each, interleaved): pool off best %.3f ms mean %.3f ms; pool on best %.3f ms mean %.3f ms\n",
                   file_count, reps, (double)best_t[0] / 1e6, (double)sum_t[0] / (double)reps / 1e6, (double)best_t[1] / 1e6,
                   (double)sum_t[1] / (double)reps / 1e6);
            fflush(stdout);
            _exit(ok && bad == 0u ? 0 : 3);
        }
    }
    return result;
}

int main(int argc, char** argv)
{
    int result;
    bool done = false;
    if (argc >= 2 && strcmp(argv[1], "--perf-stages") == 0)
    {
        result = wf_run_perf_stages_cmd(argc, argv);
    }
    else
    {
        if (argc >= 4 && strcmp(argv[1], "--bench-restore") == 0)
        {
            result = wf_bench_restore_cmd(argc, argv);
        }
        else
        {
            if (argc >= 3 && strcmp(argv[1], "--dump-baked-predefs") == 0)
            {
                result = wf_dump_baked_predefs_cold(argv[2]);
            }
            else
            {
                if (argc >= 2 && strcmp(argv[1], "--test") == 0)
                {
                    result = wf_run_oracle_test();
                }
                else
                {
                    if (argc >= 3 && strcmp(argv[1], "--gen-corpus") == 0)
                    {
                        const uint64_t bytes = argc >= 4 ? (uint64_t)strtoull(argv[3], NULL, 10) : UINT64_C(9507037);
                        result = wf_generate_corpus(argv[2], bytes);
                    }
                    else
                    {
                        if (argc >= 3 && strcmp(argv[1], "--gen-sqlite-density") == 0)
                        {
                            const uint64_t bytes = argc >= 4 ? (uint64_t)strtoull(argv[3], NULL, 10) : UINT64_C(9507037);
                            result = wf_generate_sqlite_density_corpus(argv[2], bytes);
                        }
                        else
                        {
                            if (argc >= 3 && strcmp(argv[1], "--gen-sqlite-exact") == 0)
                            {
                                const uint64_t bytes = argc >= 4 ? (uint64_t)strtoull(argv[3], NULL, 10) : UINT64_C(9507037);
                                result = wf_generate_sqlite_exact_corpus(argv[2], bytes);
                            }
                            else
                            {
                                if (argc >= 3 && strcmp(argv[1], "--gen-sqlite-1x") == 0)
                                {
                                    const uint64_t bytes = argc >= 4 ? (uint64_t)strtoull(argv[3], NULL, 10) : UINT64_C(9507037);
                                    result = wf_generate_sqlite_1x_corpus(argv[2], bytes);
                                }
                                else
                                {
                                    // Milestone 0: cold & warm zero-fault huge-page slab I/O floor benchmark.
                                    if (argc >= 5 && strcmp(argv[1], "--bench-io") == 0)
                                    {
                                        const char* const in_path = argv[2];
                                        const char* const out_path = argv[3];
                                        const uint32_t reps = (uint32_t)strtoul(argv[4], NULL, 10);
                                        if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
                                        {
                                            result = 1;
                                        }
                                        else
                                        {
                                            const uint64_t t0 = wf_now_ns();
                                            for (uint32_t r = 0u; r < reps; r += 1u)
                                            {
                                                if (!wf_read_source_into_slab(&eng, in_path))
                                                {
                                                    result = 1;
                                                    done = true;
                                                    break;
                                                }
                                                eng.elf_out_size = 2400000u;
                                                if (!wf_write_elf_file(&eng, out_path))
                                                {
                                                    result = 1;
                                                    done = true;
                                                    break;
                                                }
                                            }
                                            if (!done)
                                            {
                                                const uint64_t t1 = wf_now_ns();
                                                const double ms = (double)(t1 - t0) / (double)reps / 1e6;
                                                const double gbps = ((double)eng.src_len / 1e9) / (ms / 1e3);
                                                printf("bench-io (%u reps): %.3f ms/iter (%.2f GB/s) src=%.2f MB out=2.40 MB\n", reps, ms, gbps, (double)eng.src_len / 1e6);
                                                fflush(stdout);
                                                _exit(0);
                                            }
                                        }
                                    }
                                    else
                                    {
                                        // Stages 1-3 front-end benchmark (can run directly on raw 9.51 MB sqlite3.c!).
                                        if (argc >= 4 && strcmp(argv[1], "--bench-front") == 0)
                                        {
                                            const uint32_t reps = (uint32_t)strtoul(argv[2], NULL, 10);
                                            const char* const in_path = argv[3];
                                            if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
                                            {
                                                result = 1;
                                            }
                                            else
                                            {
                                                for (int i = 4; i < argc; i += 1)
                                                {
                                                    const char* const a = argv[i];
                                                    if (strncmp(a, "-I", 2u) == 0)
                                                    {
                                                        const char* dir = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                                                        if (dir != NULL && eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
                                                        {
                                                            eng.inc_dirs[eng.inc_dir_count++] = dir;
                                                        }
                                                    }
                                                    else if (strcmp(a, "-isystem") == 0 && i + 1 < argc)
                                                    {
                                                        if (eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
                                                        {
                                                            eng.inc_dirs[eng.inc_dir_count++] = argv[++i];
                                                        }
                                                    }
                                                    else if (strncmp(a, "-D", 2u) == 0)
                                                    {
                                                        const char* def = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                                                        if (def != NULL && eng.cli_define_count < BUSTER_WF_MAX_CLI_DEFS)
                                                        {
                                                            eng.cli_defines[eng.cli_define_count++] = def;
                                                        }
                                                    }
                                                    else if (strncmp(a, "-U", 2u) == 0)
                                                    {
                                                        const char* ud = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                                                        if (ud != NULL && eng.cli_undef_count < 64u)
                                                        {
                                                            eng.cli_undefs[eng.cli_undef_count++] = ud;
                                                        }
                                                    }
                                                    else if (strcmp(a, "-include") == 0 && i + 1 < argc)
                                                    {
                                                        if (eng.cli_include_count < 16u)
                                                        {
                                                            eng.cli_includes[eng.cli_include_count++] = argv[++i];
                                                        }
                                                    }
                                                }
                                                if (!wf_read_source_into_slab(&eng, in_path))
                                                {
                                                    result = 1;
                                                }
                                                else
                                                {
                                                    // 1 warmup pass to fault huge pages. A pass that fails has no time to report.
                                                    bool ok = wf_run_frontend_only(&eng, false);
                                                    WfTimings sum = { 0 };
                                                    const uint64_t t0 = wf_now_ns();
                                                    for (uint32_t r = 0u; ok && r < reps; r += 1u)
                                                    {
                                                        wf_engine_reset_warm(&eng);
                                                        ok = wf_run_frontend_only(&eng, true);
                                                        sum.lex_ns += eng.stats.lex_ns;
                                                        sum.intern_ns += eng.stats.intern_ns;
                                                        sum.pp_ns += eng.stats.pp_ns;
                                                        sum.struct_ns += eng.stats.struct_ns;
                                                        sum.total_tokens += eng.stats.total_tokens;
                                                        sum.total_idents += eng.stats.total_idents;
                                                        sum.t0_hits += eng.stats.t0_hits;
                                                        sum.l1_hits += eng.stats.l1_hits;
                                                    }
                                                    const uint64_t t1 = wf_now_ns();
                                                    if (ok)
                                                    {
                                                        wf_print_stage_report("bench-front (Stages 1-3 warm)", eng.src_len, &sum, t1 - t0, reps);
                                                    }
                                                    else
                                                    {
                                                        fprintf(stderr, "bench-front failed on %s: %s\n", in_path, eng.fail_reason != NULL ? eng.fail_reason : "?");
                                                    }
                                                    fflush(stdout);
                                                    _exit(ok ? 0 : 1);
                                                }
                                            }
                                        }
                                        else
                                        {
                                            // Full end-to-end Stages 0-5 warm benchmark (read + lex + intern + pp + struct + lower + encode + elf + write!).
                                            if (argc >= 5 && strcmp(argv[1], "--bench-warm") == 0)
                                            {
                                                const uint32_t reps = (uint32_t)strtoul(argv[2], NULL, 10);
                                                const char* const in_path = argv[3];
                                                const char* const out_path = argv[4];
                                                if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
                                                {
                                                    result = 1;
                                                }
                                                else
                                                {
                                                    for (int i = 5; i < argc; i += 1)
                                                    {
                                                        const char* const a = argv[i];
                                                        if (strncmp(a, "-I", 2u) == 0)
                                                        {
                                                            const char* dir = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                                                            if (dir != NULL && eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
                                                            {
                                                                eng.inc_dirs[eng.inc_dir_count++] = dir;
                                                            }
                                                        }
                                                        else if (strcmp(a, "-isystem") == 0 && i + 1 < argc)
                                                        {
                                                            if (eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
                                                            {
                                                                eng.inc_dirs[eng.inc_dir_count++] = argv[++i];
                                                            }
                                                        }
                                                        else if (strncmp(a, "-D", 2u) == 0)
                                                        {
                                                            const char* def = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                                                            if (def != NULL && eng.cli_define_count < BUSTER_WF_MAX_CLI_DEFS)
                                                            {
                                                                eng.cli_defines[eng.cli_define_count++] = def;
                                                            }
                                                        }
                                                        else if (strncmp(a, "-U", 2u) == 0)
                                                        {
                                                            const char* ud = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                                                            if (ud != NULL && eng.cli_undef_count < 64u)
                                                            {
                                                                eng.cli_undefs[eng.cli_undef_count++] = ud;
                                                            }
                                                        }
                                                        else if (strcmp(a, "-include") == 0 && i + 1 < argc)
                                                        {
                                                            if (eng.cli_include_count < 16u)
                                                            {
                                                                eng.cli_includes[eng.cli_include_count++] = argv[++i];
                                                            }
                                                        }
                                                        else if (strcmp(a, "--tile-target") == 0 && i + 1 < argc)
                                                        {
                                                            eng.tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
                                                        }
                                                        else if (strcmp(a, "-ansi") == 0)
                                                        {
                                                            eng.pp_c_std = WF_C_STD_90;
                                                            eng.pp_strict_ansi = true;
                                                        }
                                                        else if (strncmp(a, "-std=", 5u) == 0)
                                                        {
                                                            (void)wf_cli_lookup_std(a + 5, &eng.pp_c_std, &eng.pp_strict_ansi);
                                                        }
                                                    }
                                                    // 1 warmup compile to pre-fault the huge-page slab.
                                                    if (!wf_read_source_into_slab(&eng, in_path) || !wf_compile_memory(&eng, false) || !wf_write_elf_file(&eng, out_path))
                                                    {
                                                        fprintf(stderr, "warmup failed: %s\n", eng.fail_reason != NULL ? eng.fail_reason : "io");
                                                        result = 1;
                                                    }
                                                    else
                                                    {
                                                        WfTimings sum = { 0 };
                                                        const uint64_t t0 = wf_now_ns();
                                                        for (uint32_t r = 0u; r < reps; r += 1u)
                                                        {
                                                            wf_engine_reset_warm(&eng);
                                                            const uint64_t tr0 = wf_now_ns();
                                                            const bool rd = wf_read_source_into_slab(&eng, in_path);
                                                            const uint64_t tr1 = wf_now_ns();
                                                            const bool ok = rd && wf_compile_memory(&eng, true);
                                                            const uint64_t tw0 = wf_now_ns();
                                                            const bool wr = ok && wf_write_elf_file(&eng, out_path);
                                                            const uint64_t tw1 = wf_now_ns();
                                                            if (!wr)
                                                            {
                                                                fprintf(stderr, "compile failed: %s\n", eng.fail_reason != NULL ? eng.fail_reason : "io");
                                                                result = 1;
                                                                done = true;
                                                                break;
                                                            }
                                                            sum.io_read_ns += tr1 - tr0;
                                                            sum.lex_ns += eng.stats.lex_ns;
                                                            sum.intern_ns += eng.stats.intern_ns;
                                                            sum.pp_ns += eng.stats.pp_ns;
                                                            sum.struct_ns += eng.stats.struct_ns;
                                                            sum.lower_ns += eng.stats.lower_ns;
                                                            sum.elf_write_ns += eng.stats.elf_write_ns + (tw1 - tw0);
                                                            sum.total_tokens += eng.stats.total_tokens;
                                                            sum.total_idents += eng.stats.total_idents;
                                                            sum.t0_hits += eng.stats.t0_hits;
                                                            sum.l1_hits += eng.stats.l1_hits;
                                                            sum.total_mops += eng.stats.total_mops;
                                                            sum.total_text_bytes += eng.stats.total_text_bytes;
                                                            sum.total_funcs += eng.stats.total_funcs;
                                                        }
                                                        if (!done)
                                                        {
                                                            const uint64_t t1 = wf_now_ns();
                                                            wf_print_stage_report("bench-warm (End-to-End Stages 0-5)", eng.src_len, &sum, t1 - t0, reps);
                                                            fflush(stdout);
                                                            _exit(0);
                                                        }
                                                    }
                                                }
                                            }
                                            else
                                            {
                                                // Multi-TU warm batch benchmark: `--bench-batch <reps> [flags...] -- file1.c file2.c ...`
                                                if (argc >= 4 && strcmp(argv[1], "--bench-batch") == 0)
                                                {
                                                    const uint32_t reps = (uint32_t)strtoul(argv[2], NULL, 10);
                                                    if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
                                                    {
                                                        result = 1;
                                                    }
                                                    else
                                                    {
                                                        const char* files[2048];
                                                        uint32_t file_count = 0u;
                                                        const char* out_dir = NULL;
                                                        bool after_sep = false;
                                                        for (int i = 3; i < argc; i += 1)
                                                        {
                                                            const char* const a = argv[i];
                                                            if (!after_sep && strcmp(a, "--") == 0)
                                                            {
                                                                after_sep = true;
                                                                continue;
                                                            }
                                                            if (!after_sep)
                                                            {
                                                                if (strcmp(a, "--out-dir") == 0 && i + 1 < argc)
                                                                {
                                                                    out_dir = argv[++i];
                                                                    continue;
                                                                }
                                                                if (strcmp(a, "--tile-target") == 0 && i + 1 < argc)
                                                                {
                                                                    eng.tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
                                                                    continue;
                                                                }
                                                                if (strcmp(a, "--no-preamble-pool") == 0)
                                                                {
                                                                    eng.pre_pool_off = true;
                                                                    continue;
                                                                }
                                                                if (strcmp(a, "-nostdinc") == 0)
                                                                {
                                                                    eng.pp_nostdinc = true;
                                                                    continue;
                                                                }
                                                                if (strncmp(a, "-I", 2u) == 0)
                                                                {
                                                                    const char* dir = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                                                                    if (dir != NULL && eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
                                                                    {
                                                                        eng.inc_dirs[eng.inc_dir_count++] = dir;
                                                                    }
                                                                    continue;
                                                                }
                                                                if ((strcmp(a, "-isystem") == 0 || strcmp(a, "-iquote") == 0) && i + 1 < argc)
                                                                {
                                                                    if (eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS)
                                                                    {
                                                                        eng.inc_dirs[eng.inc_dir_count++] = argv[++i];
                                                                    }
                                                                    continue;
                                                                }
                                                                if (strncmp(a, "-D", 2u) == 0)
                                                                {
                                                                    const char* def = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                                                                    if (def != NULL && eng.cli_define_count < BUSTER_WF_MAX_CLI_DEFS)
                                                                    {
                                                                        eng.cli_defines[eng.cli_define_count++] = def;
                                                                    }
                                                                    continue;
                                                                }
                                                                if (strncmp(a, "-U", 2u) == 0)
                                                                {
                                                                    const char* ud = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                                                                    if (ud != NULL && eng.cli_undef_count < 64u)
                                                                    {
                                                                        eng.cli_undefs[eng.cli_undef_count++] = ud;
                                                                    }
                                                                    continue;
                                                                }
                                                                if (strcmp(a, "-include") == 0 && i + 1 < argc)
                                                                {
                                                                    if (eng.cli_include_count < 16u)
                                                                    {
                                                                        eng.cli_includes[eng.cli_include_count++] = argv[++i];
                                                                    }
                                                                    continue;
                                                                }
                                                                if (strcmp(a, "-ansi") == 0)
                                                                {
                                                                    eng.pp_c_std = WF_C_STD_90;
                                                                    eng.pp_strict_ansi = true;
                                                                    continue;
                                                                }
                                                                if (strncmp(a, "-std=", 5u) == 0)
                                                                {
                                                                    (void)wf_cli_lookup_std(a + 5, &eng.pp_c_std, &eng.pp_strict_ansi);
                                                                    continue;
                                                                }
                                                                if (a[0] == '-')
                                                                {
                                                                    continue;
                                                                }
                                                            }
                                                            if (file_count < 2048u)
                                                            {
                                                                files[file_count++] = a;
                                                            }
                                                        }
                                                        if (file_count == 0u)
                                                        {
                                                            result = 1;
                                                        }
                                                        else
                                                        {
                                                            eng.batch_mode = file_count > 1u;
                                                            eng.batch_large = file_count >= 256u;
                                                            // 1 warmup pass across all files to pre-fault slab + include dir FDs.
                                                            uint64_t total_src_bytes = 0u;
                                                            char obuf[1024];
                                                            for (uint32_t fi = 0u; fi < file_count; fi += 1u)
                                                            {
                                                                if (fi != 0u)
                                                                {
                                                                    if (wf_pre_pool_active(&eng))
                                                                    {
                                                                        eng.deferred_warm_reset = true;
                                                                    }
                                                                    else
                                                                    {
                                                                        wf_engine_reset_warm(&eng);
                                                                    }
                                                                }
                                                                eng.batch_rem_plus1 = file_count - fi;
                                                                if (!wf_compile_unit_pooled(&eng, files[fi], false))
                                                                {
                                                                    fprintf(stderr, "batch warmup failed on %s: %s\n", files[fi], eng.fail_reason != NULL ? eng.fail_reason : "io");
                                                                    result = 1;
                                                                    done = true;
                                                                    break;
                                                                }
                                                                total_src_bytes += eng.src_len;
                                                                if (out_dir != NULL)
                                                                {
                                                                    const char* slash = strrchr(files[fi], '/');
                                                                    const char* base = slash != NULL ? slash + 1 : files[fi];
                                                                    size_t blen = strlen(base);
                                                                    if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c')
                                                                    {
                                                                        blen -= 2u;
                                                                    }
                                                                    snprintf(obuf, sizeof(obuf), "%s/%.*s.o", out_dir, (int)blen, base);
                                                                    if (!wf_write_elf_file(&eng, obuf))
                                                                    {
                                                                        result = 1;
                                                                        done = true;
                                                                        break;
                                                                    }
                                                                }
                                                            }
                                                            if (!done)
                                                            {
                                                                WfTimings sum = { 0 };
                                                                const uint64_t t0 = wf_now_ns();
                                                                for (uint32_t r = 0u; !done && r < reps; r += 1u)
                                                                {
                                                                    wf_hdr_pool_reset_cold(&eng);
                                                                    if (eng.pre_pool != NULL)
                                                                    {
                                                                        wf_pre_pool_clear_cold(eng.pre_pool);
                                                                    }
                                                                    for (uint32_t fi = 0u; fi < file_count; fi += 1u)
                                                                    {
                                                                        if (fi == 0u || !wf_pre_pool_active(&eng))
                                                                        {
                                                                            wf_engine_reset_warm(&eng);
                                                                        }
                                                                        else
                                                                        {
                                                                            eng.deferred_warm_reset = true;
                                                                        }
                                                                        eng.batch_rem_plus1 = file_count - fi;
                                                                        const bool ok = wf_compile_unit_pooled(&eng, files[fi], true);
                                                                        const uint64_t tw0 = wf_now_ns();
                                                                        bool wr = ok;
                                                                        if (wr && out_dir != NULL)
                                                                        {
                                                                            const char* slash = strrchr(files[fi], '/');
                                                                            const char* base = slash != NULL ? slash + 1 : files[fi];
                                                                            size_t blen = strlen(base);
                                                                            if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c')
                                                                            {
                                                                                blen -= 2u;
                                                                            }
                                                                            snprintf(obuf, sizeof(obuf), "%s/%.*s.o", out_dir, (int)blen, base);
                                                                            wr = wf_write_elf_file(&eng, obuf);
                                                                        }
                                                                        const uint64_t tw1 = wf_now_ns();
                                                                        if (!wr)
                                                                        {
                                                                            fprintf(stderr, "batch failed on %s: %s\n", files[fi], eng.fail_reason != NULL ? eng.fail_reason : "io");
                                                                            result = 1;
                                                                            done = true;
                                                                            break;
                                                                        }
                                                                        sum.io_read_ns += eng.stats.io_read_ns;
                                                                        sum.lex_ns += eng.stats.lex_ns;
                                                                        sum.intern_ns += eng.stats.intern_ns;
                                                                        sum.pp_ns += eng.stats.pp_ns;
                                                                        sum.struct_ns += eng.stats.struct_ns;
                                                                        sum.lower_ns += eng.stats.lower_ns;
                                                                        sum.elf_write_ns += eng.stats.elf_write_ns + (tw1 - tw0);
                                                                        sum.total_tokens += eng.stats.total_tokens;
                                                                        sum.total_idents += eng.stats.total_idents;
                                                                        sum.t0_hits += eng.stats.t0_hits;
                                                                        sum.l1_hits += eng.stats.l1_hits;
                                                                        sum.total_mops += eng.stats.total_mops;
                                                                        sum.total_text_bytes += eng.stats.total_text_bytes;
                                                                        sum.total_funcs += eng.stats.total_funcs;
                                                                    }
                                                                }
                                                                if (!done)
                                                                {
                                                                    const uint64_t t1 = wf_now_ns();
                                                                    char lbl[96];
                                                                    snprintf(lbl, sizeof(lbl), "bench-batch (%u units, %u reps)", file_count, reps);
                                                                    wf_print_stage_report(lbl, total_src_bytes, &sum, t1 - t0, reps);
                                                                    wf_pre_pool_report(&eng, stdout);
                                                                    fflush(stdout);
                                                                    _exit(0);
                                                                }
                                                            }
                                                        }
                                                    }
                                                }
                                                else
                                                {
                                                    // GCC/Clang-compatible CLI: `buster-wf [-nostdinc] [-I...] [-D...] [-U...] [-include ...] -c input.c [-o output.o]`
                                                    // Also supports multi-file single-process batch: `buster-wf [flags...] -c file1.c file2.c ...` (writes <basename>.o in CWD).
                                                    if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
                                                    {
                                                        fprintf(stderr, "fatal error: wavefront engine init failed\n");
                                                        result = 1;
                                                    }
                                                    else
                                                    {
                                                        WfCli* const cli = &wf_driver_cli;
                                                        bool do_census = false;
                                                        bool no_write = false;
                                                        bool preamble_pool = true;
                                                        bool preamble_stats = false;
                                                        const char* census_json_path = NULL;
                                                        const char* census_fns_path = NULL;
                                                        const char* census_skip_tsv_path = NULL;
                                                        const char* census_skip_expect_path = NULL;
                                                        const char* record_path = NULL;
                                                        const char* dump_mops_path = NULL;
                                                        const char* replay_mops_path = NULL;
                                                        cli->tool = "buster-wf";
                                                        for (int i = 1; i < argc; i += 1)
                                                        {
                                                            const char* const a = argv[i];
                                                            if (strcmp(a, "--tile-target") == 0 && i + 1 < argc)
                                                            {
                                                                eng.tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
                                                            }
                                                            else if (strcmp(a, "--wf-pipe") == 0)
                                                            {
                                                                eng.pipe_mode = true;
                                                            }
                                                            else if (strcmp(a, "--census") == 0)
                                                            {
                                                                do_census = true;
                                                            }
                                                            else if (strcmp(a, "--census-json") == 0 && i + 1 < argc)
                                                            {
                                                                do_census = true;
                                                                census_json_path = argv[++i];
                                                            }
                                                            else if (strcmp(a, "--census-fns") == 0 && i + 1 < argc)
                                                            {
                                                                do_census = true;
                                                                census_fns_path = argv[++i];
                                                            }
                                                            else if (strcmp(a, "--census-skip-tsv") == 0 && i + 1 < argc)
                                                            {
                                                                do_census = true;
                                                                census_skip_tsv_path = argv[++i];
                                                            }
                                                            else if (strcmp(a, "--census-skip-expect") == 0 && i + 1 < argc)
                                                            {
                                                                do_census = true;
                                                                census_skip_expect_path = argv[++i];
                                                            }
                                                            else if (strcmp(a, "--record") == 0 && i + 1 < argc)
                                                            {
                                                                record_path = argv[++i];
                                                            }
                                                            else if (strcmp(a, "--dump-mops") == 0 && i + 1 < argc)
                                                            {
                                                                dump_mops_path = argv[++i];
                                                            }
                                                            else if (strcmp(a, "--replay-mops") == 0 && i + 1 < argc)
                                                            {
                                                                replay_mops_path = argv[++i];
                                                            }
                                                            else if (strcmp(a, "--no-write") == 0)
                                                            {
                                                                no_write = true;
                                                            }
                                                            else if (strcmp(a, "--no-trigraph-memory") == 0)
                                                            {
#if BUSTER_WF_ENABLE_TRACE
                                                                wf_test_no_trigraph_memory = true;
#endif
                                                            }
                                                            else if (strcmp(a, "--short-read") == 0 && i + 1 < argc)
                                                            {
                                                                i += 1;
#if BUSTER_WF_ENABLE_TRACE
                                                                wf_test_short_read = (uint32_t)strtoul(argv[i], NULL, 10);
#endif
                                                            }
                                                            else if (strcmp(a, "--short-write") == 0 && i + 1 < argc)
                                                            {
                                                                i += 1;
#if BUSTER_WF_ENABLE_TRACE
                                                                wf_test_short_write = (uint32_t)strtoul(argv[i], NULL, 10);
                                                                eng.elf_direct_data = true;
#endif
                                                            }
                                                            else if (strcmp(a, "--no-preamble-pool") == 0)
                                                            {
                                                                preamble_pool = false;
                                                            }
                                                            else if (strcmp(a, "--preamble-stats") == 0)
                                                            {
                                                                preamble_stats = true;
                                                            }
                                                            else if ((strcmp(a, "--lanes") == 0 || strcmp(a, "--lane-cpus") == 0) && i + 1 < argc)
                                                            {
                                                                i += 1;
                                                            }
                                                            else
                                                            {
                                                                wf_cli_take(cli, argc, argv, &i);
                                                            }
                                                        }
                                                        wf_cli_apply(cli, &eng);
                                                        const uint32_t in_count = cli->in_count;
                                                        char* const* const in_files = cli->in_files;
                                                        const char* const out_path = cli->out_path;
                                                        if (replay_mops_path != NULL)
                                                        {
                                                            result = wf_mop_replay(replay_mops_path, &eng) ? 0 : 1;
                                                        }
                                                        else if (!wf_cli_check(cli))
                                                        {
                                                            fprintf(stderr, "usage: buster-wf [-nostdinc] [-I dir] [-D NAME[=VAL]] [-U NAME] [--tile-target N] [--census] [--census-json out.json] [--census-skip-tsv out.tsv] [--census-skip-expect reviewed.tsv] [--record out.wfr] [--dump-mops out.wfo0] [--no-write] [--short-write N] -c input.c [-o output.o] [@manifest]\n"
                                                                            "       buster-wf --replay-mops in.wfo0\n");
                                                            result = 1;
                                                        }
                                                        else if (dump_mops_path != NULL &&
                                                                 (no_write || in_count != 1u || cli->manifest_path != NULL || do_census ||
                                                                  record_path != NULL || dump_mops_path[0] == '\0'))
                                                        {
                                                            fprintf(stderr, "buster-wf: error: --dump-mops needs one input, an object output, and no manifest/census/record/no-write\n");
                                                            result = 1;
                                                        }
                                                        else if (cli->manifest_path != NULL)
                                                        {
                                                            if (do_census || record_path != NULL || no_write)
                                                            {
                                                                fprintf(stderr, "buster-wf: error: a manifest cannot be combined with --census, --record or --no-write\n");
                                                                result = 1;
                                                            }
                                                            else
                                                            {
                                                                WfManifest manifest;
                                                                if (!wf_manifest_load(cli, &manifest))
                                                                {
                                                                    result = 1;
                                                                }
                                                                else
                                                                {
                                                                    eng.batch_mode = manifest.job_count > 1u;
                                                                    eng.batch_large = manifest.job_count >= 256u;
                                                                    eng.pre_pool_off = !preamble_pool;
                                                                    if (manifest.any_dep)
                                                                    {
                                                                        eng.dep_track = true;
                                                                    }
                                                                    if (!wf_manifest_run(&eng, cli, &manifest))
                                                                    {
                                                                        result = 1;
                                                                    }
                                                                    else
                                                                    {
                                                                        if (preamble_stats)
                                                                        {
                                                                            wf_pre_pool_report(&eng, stderr);
                                                                        }
                                                                        wf_manifest_destroy(&manifest);
                                                                        fflush(stdout);
                                                                        _exit(0);
                                                                    }
                                                                    wf_manifest_destroy(&manifest);
                                                                }
                                                            }
                                                        }
                                                        else
                                                        {
                                                            eng.batch_mode = in_count > 1u;
                                                            eng.batch_large = in_count >= 256u;
                                                            // The census and the recorder observe header processing, which a restored unit skips.
                                                            eng.pre_pool_off = !preamble_pool || do_census || record_path != NULL || dump_mops_path != NULL;
                                                            if (do_census)
                                                            {
                                                                memset(&g_census, 0, sizeof(g_census));
                                                                if (census_fns_path != NULL)
                                                                {
                                                                    FILE* const tsv_fp = fopen(census_fns_path, "wb");
                                                                    if (tsv_fp == NULL)
                                                                    {
                                                                        fprintf(stderr, "fatal error: failed to open census fns %s\n", census_fns_path);
                                                                        result = 1;
                                                                        done = true;
                                                                    }
                                                                    else
                                                                    {
                                                                        fprintf(tsv_fp, "unit\tfunc\tbody_toks\tnparams\tnlocals\tmops\tstruct_loops\tfwd_gotos\tbwd_gotos\tcomputed_gotos\tirreducible\tis_acyclic\texplicit_calls\timplicit_calls\tis_leaf\tcfg_status\n");
                                                                        g_census.fn_tsv_fp = tsv_fp;
                                                                    }
                                                                }
                                                                eng.census = &g_census;
                                                            }
                                                            else if (dump_mops_path != NULL)
                                                            {
                                                                memset(&g_census, 0, sizeof(g_census));
                                                                g_census.mop_sink = wf_mop_rec_sink;
                                                                eng.census = &g_census;
                                                            }
                                                            if (record_path != NULL)
                                                            {
                                                                memset(&g_rec, 0, sizeof(g_rec));
                                                                eng.rec = &g_rec;
                                                            }

                                                            WfBatchPlan batch_plan;
                                                            const bool use_batch_plan = !done && in_count >= BUSTER_WF_BATCH_MIN_UNITS && !eng.pre_pool_off &&
                                                                                        cli->include_count == 0u && out_path == NULL &&
                                                                                        wf_batch_preread_cold(&eng, in_count, in_files, &batch_plan);
                                                            char obuf[1024];
                                                            for (uint32_t idx = 0u; idx < in_count && !done; idx += 1u)
                                                            {
                                                                const uint32_t fi = use_batch_plan ? batch_plan.order[idx] : idx;
                                                                if (idx != 0u)
                                                                {
                                                                    if (wf_pre_pool_active(&eng))
                                                                    {
                                                                        eng.deferred_warm_reset = true;
                                                                    }
                                                                    else
                                                                    {
                                                                        wf_engine_reset_warm(&eng);
                                                                    }
                                                                }
                                                                if (do_census)
                                                                {
                                                                    g_census.cur_unit_name = in_files[fi];
                                                                }
                                                                eng.batch_rem_plus1 = in_count - idx;
                                                                const char* dst_o = out_path;
                                                                if (dst_o == NULL && !no_write)
                                                                {
                                                                    const char* slash = strrchr(in_files[fi], '/');
                                                                    const char* base = slash != NULL ? slash + 1 : in_files[fi];
                                                                    size_t blen = strlen(base);
                                                                    if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c')
                                                                    {
                                                                        blen -= 2u;
                                                                    }
                                                                    snprintf(obuf, sizeof(obuf), "%.*s.o", (int)blen, base);
                                                                    dst_o = obuf;
                                                                }
                                                                if (in_count == 1u && !no_write && !do_census && record_path == NULL &&
                                                                    dump_mops_path == NULL && dst_o != NULL
#if BUSTER_WF_ENABLE_TRACE
                                                                    && wf_test_short_write == 0u
#endif
                                                                )
                                                                {
                                                                    (void)wf_elf_map_begin_cold(&eng, dst_o, 4u << 20, true, false, 0u);
                                                                }
                                                                const bool built = use_batch_plan
                                                                                       ? wf_batch_compile_unit_cold(&eng, &batch_plan, fi, in_files[fi])
                                                                                       : wf_compile_unit_pooled(&eng, in_files[fi], false);
                                                                if (!built ||
                                                                    (dump_mops_path != NULL && !wf_mop_rec_write(dump_mops_path, &eng)) ||
                                                                    (!no_write && cli->dep_write && !wf_cli_write_depfile(cli, &eng, in_files[fi], dst_o)) ||
                                                                    (!no_write && !wf_write_elf_file(&eng, dst_o)))
                                                                {
                                                                    if (eng.elf_map != NULL)
                                                                    {
                                                                        wf_elf_map_abort_cold(&eng, true);
                                                                    }
                                                                    if (!no_write)
                                                                    {
                                                                        wf_cli_remove_failed_input(cli, in_files[fi], dst_o);
                                                                    }
                                                                    if (g_census.fn_tsv_fp != NULL)
                                                                    {
                                                                        fclose((FILE*)g_census.fn_tsv_fp);
                                                                        g_census.fn_tsv_fp = NULL;
                                                                    }
                                                                    wf_census_release_cold(&g_census);
                                                                    fprintf(stderr, "fatal error: wavefront compile failed (%s): %s\n", in_files[fi],
                                                                            eng.fail_reason != NULL ? eng.fail_reason : "memory/io");
                                                                    wf_rec_destroy_cold(&g_rec);
                                                                    result = 1;
                                                                    done = true;
                                                                    break;
                                                                }
                                                            }
                                                            if (!done)
                                                            {
                                                                if (preamble_stats)
                                                                {
                                                                    wf_pre_pool_report(&eng, stderr);
                                                                }
                                                                if (do_census)
                                                                {
                                                                    if (g_census.fn_tsv_fp != NULL)
                                                                    {
                                                                        fclose((FILE*)g_census.fn_tsv_fp);
                                                                        g_census.fn_tsv_fp = NULL;
                                                                    }
                                                                    wf_census_release_cold(&g_census);
                                                                    wf_print_census_report(&g_census);
                                                                    if (!done && census_json_path != NULL && !wf_write_census_json(&g_census, census_json_path))
                                                                    {
                                                                        fprintf(stderr, "fatal error: failed to write census json %s\n", census_json_path);
                                                                        wf_rec_destroy_cold(&g_rec);
                                                                        result = 1;
                                                                        done = true;
                                                                    }
                                                                    if (!done && census_skip_tsv_path != NULL && !wf_write_skip_tsv(&g_census, census_skip_tsv_path))
                                                                    {
                                                                        fprintf(stderr, "fatal error: failed to write skip census tsv %s\n", census_skip_tsv_path);
                                                                        wf_rec_destroy_cold(&g_rec);
                                                                        result = 1;
                                                                        done = true;
                                                                    }
                                                                    if (!done && census_skip_expect_path != NULL && !wf_check_skip_expect(&g_census, census_skip_expect_path))
                                                                    {
                                                                        wf_rec_destroy_cold(&g_rec);
                                                                        result = 1;
                                                                        done = true;
                                                                    }
                                                                }
                                                                if (!done)
                                                                {
                                                                    if (record_path != NULL)
                                                                    {
                                                                        if (!wf_rec_write_file_cold(&g_rec, record_path))
                                                                        {
                                                                            fprintf(stderr, "fatal error: failed to write recording %s\n", record_path);
                                                                            wf_rec_destroy_cold(&g_rec);
                                                                            result = 1;
                                                                            done = true;
                                                                        }
                                                                        else
                                                                        {
                                                                            printf("recorded %s: units=%u funcs=%u toks=%u events=%u syms=%u structs=%u fields=%u\n",
                                                                                   record_path, g_rec.cur_unit, g_rec.func_count, g_rec.tok_count,
                                                                                   g_rec.ev_count, g_rec.sym_count, g_rec.struct_count, g_rec.field_count);
                                                                            wf_rec_destroy_cold(&g_rec);
                                                                        }
                                                                    }
                                                                    if (!done)
                                                                    {
                                                                        fflush(stdout);
                                                                        _exit(0);
                                                                    }
                                                                }
                                                            }
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return result;
}
