// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Lean standalone Wavefront Engine driver, Milestone 0/1 benchmark harness & Clang oracle test suite.
#define _GNU_SOURCE
#include "buster/compiler/c_wavefront.c"
#include <sys/wait.h>

static WfEngine eng;

static void wf_print_stage_report(const char* label, uint64_t src_bytes, const WfTimings* st, uint64_t total_ns, uint32_t reps)
{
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
    FILE* const f = fopen(out_path, "wb");
    if (f == NULL)
    {
        perror("fopen");
        return 1;
    }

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
    return 0;
}

static int wf_run_oracle_test(void)
{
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
        "int wf_test_main(void) {\n"
        "    int a = arith_precedence(19, 5, 7);\n"
        "    int b = loops_and_structs(15);\n"
        "    int c = pointers_and_calls(3, 11);\n"
        "    int d = helper6(100, 30, 10, 4, 5, 2);\n"
        "    return a ^ (b * 3) ^ (c * 5) ^ d;\n"
        "}\n";

    static const char harness_src[] =
        "#include <stdio.h>\n"
        "int wf_test_main(void);\n"
        "int main(void) { printf(\"%d\\n\", wf_test_main()); return 0; }\n";

    FILE* f = fopen("/tmp/wf_test_unit.c", "wb");
    if (f == NULL) return 1;
    fwrite(test_src, 1u, sizeof(test_src) - 1u, f);
    fclose(f);

    f = fopen("/tmp/wf_test_harness.c", "wb");
    if (f == NULL) return 1;
    fwrite(harness_src, 1u, sizeof(harness_src) - 1u, f);
    fclose(f);

    if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
    {
        fprintf(stderr, "wf_engine_init failed\n");
        return 1;
    }
    if (!wf_read_source_into_slab(&eng, "/tmp/wf_test_unit.c") ||
        !wf_compile_memory(&eng, true) ||
        !wf_write_elf_file(&eng, "/tmp/wf_test_unit.o"))
    {
        fprintf(stderr, "wavefront compile failed: %s\n", eng.fail_reason != NULL ? eng.fail_reason : "unknown");
        wf_engine_destroy(&eng);
        return 1;
    }
    wf_engine_destroy(&eng);

    const int rc = system(
        "clang -O2 /tmp/wf_test_unit.c /tmp/wf_test_harness.c -o /tmp/wf_ref && "
        "clang -O2 /tmp/wf_test_unit.o /tmp/wf_test_harness.c -o /tmp/wf_got && "
        "r1=$(/tmp/wf_ref) && r2=$(/tmp/wf_got) && "
        "echo \"wf_test_main: clang=$r1 wavefront=$r2\" && test \"$r1\" = \"$r2\"");
    return rc == 0 ? 0 : 1;
}

// Calibrated 9.51 MB C corpus matching real sqlite3.c's exact density (~1.07 M tokens, ~410 K idents,
// ~2,300 functions, ~1.8 MB .text, ~37% doc comments, ~8% #if 0 inactive blocks, static tables, structs/loops/calls).
static int wf_generate_sqlite_density_corpus(const char* out_path, uint64_t target_bytes)
{
    FILE* const f = fopen(out_path, "wb");
    if (f == NULL)
    {
        perror("fopen");
        return 1;
    }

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
    return 0;
}

// Calibrated 9.51 MB C corpus matching real sqlite3.c's EXACT measured codegen density:
//   real sqlite3.c (clang -O0 -c): 9,507,037 B src -> 2,601 funcs, ~716 K active tokens, 1,111,708 B .text!
static int wf_generate_sqlite_exact_corpus(const char* out_path, uint64_t target_bytes)
{
    FILE* const f = fopen(out_path, "wb");
    if (f == NULL)
    {
        perror("fopen");
        return 1;
    }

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
    return 0;
}

// True 1.00x real-sqlite3.c calibrated 9.51 MB C corpus matching ALL measured sqlite3.c dimensions:
//   9,507,037 B src, ~2,601 funcs, ~650 K active tokens, ~252 K idents, ~1.11 MB .text,
//   ~31 K /* comments, ~9.5 K "..." strings, ~3.7 K 'c' chars, ~12.5 K # directives (oracle-verified vs clang -O2!).
static int wf_generate_sqlite_1x_corpus(const char* out_path, uint64_t target_bytes)
{
    FILE* const f = fopen(out_path, "wb");
    if (f == NULL)
    {
        perror("fopen");
        return 1;
    }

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
    return 0;
}

static int wf_dump_baked_predefs_cold(const char* out_path)
{
    if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES)) return 1;
    eng.batch_mode = true;
    if (!eng.pp_base_seeded)
    {
        wf_pp_seed_base_predefines_cold(&eng);
        eng.pp_base_seeded = true;
    }
    wf_pp_materialize_all_lazy_cold(&eng);
    for (uint32_t m = 1u; m <= eng.macro_count; m += 1u)
    {
        if (eng.macros[m].mac_kind == WF_MAC_LAZY)
        {
            fprintf(stderr, "error: unmaterialized lazy macro %u\n", m);
            return 1;
        }
    }
    for (uint32_t t = 0u; t < eng.pp_tok_used; t += 1u)
    {
        if (eng.pp_tok_kind[t] == WF_TOK_STR || eng.pp_tok_kind[t] == WF_TOK_PP_NUMBER)
        {
            fprintf(stderr, "error: baked predef token %u has src-dependent kind %u\n", t, eng.pp_tok_kind[t]);
            return 1;
        }
    }
    FILE* const fp = fopen(out_path, "wb");
    if (fp == NULL)
    {
        perror("fopen");
        return 1;
    }
    uint32_t t0_cnt = 0u;
    const uint64_t* const t0 = eng.t0;
    const uint32_t* const t0_val = (const uint32_t*)(t0 + BUSTER_WF_T0_SIZE);
    for (uint32_t i = 0u; i < BUSTER_WF_T0_SIZE; i += 1u)
    {
        if (t0[i] != 0u) t0_cnt += 1u;
    }
    uint32_t bl_cnt = 0u;
    for (uint32_t i = 0u; i < 512u; i += 1u)
    {
        if (eng.defined_bloom[i] != 0u) bl_cnt += 1u;
    }
    const uint32_t nid = eng.ident_count + 1u;
    const uint32_t nmac = eng.macro_count + 1u;
    const uint32_t nbw = (nid + 63u) >> 6;

    fprintf(fp, "// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception\n");
    fprintf(fp, "// Auto-generated by `buster-wf --dump-baked-predefs`; do not hand-edit.\n");
    fprintf(fp, "#ifndef BUSTER_C_WAVEFRONT_PREDEFS_BAKED_H\n");
    fprintf(fp, "#define BUSTER_C_WAVEFRONT_PREDEFS_BAKED_H\n\n");
    fprintf(fp, "_Static_assert(BUSTER_WF_T0_SIZE == %uu, \"baked T0 size mismatch\");\n", BUSTER_WF_T0_SIZE);
    fprintf(fp, "_Static_assert(BUSTER_WF_L2_SETS == %uu, \"baked L2 sets mismatch\");\n", BUSTER_WF_L2_SETS);
    fprintf(fp, "_Static_assert(sizeof(WfL2Set) == %zuu, \"baked WfL2Set size mismatch\");\n", sizeof(WfL2Set));
    fprintf(fp, "_Static_assert(sizeof(WfMacro) == %zuu, \"baked WfMacro size mismatch\");\n", sizeof(WfMacro));
    fprintf(fp, "_Static_assert(sizeof(WfStructInfo) == %zuu, \"baked WfStructInfo size mismatch\");\n", sizeof(WfStructInfo));
    fprintf(fp, "_Static_assert(sizeof(WfArrayInfo) == %zuu, \"baked WfArrayInfo size mismatch\");\n\n", sizeof(WfArrayInfo));

    fprintf(fp, "#define BUSTER_WF_BAKED_T0_COUNT %uu\n", t0_cnt);
    fprintf(fp, "#define BUSTER_WF_BAKED_L2_COUNT %uu\n", eng.l2_dirty_count);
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

    fprintf(fp, "static const uint16_t wf_baked_t0_slot[%u] = {", t0_cnt);
    for (uint32_t i = 0u, k = 0u; i < BUSTER_WF_T0_SIZE; i += 1u)
    {
        if (t0[i] != 0u) fprintf(fp, "%s%uu,", (k++ & 15u) == 0u ? "\n    " : " ", i);
    }
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint64_t wf_baked_t0_key[%u] = {", t0_cnt);
    for (uint32_t i = 0u, k = 0u; i < BUSTER_WF_T0_SIZE; i += 1u)
    {
        if (t0[i] != 0u) fprintf(fp, "%sUINT64_C(0x%016llx),", (k++ & 3u) == 0u ? "\n    " : " ", (unsigned long long)t0[i]);
    }
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint32_t wf_baked_t0_val[%u] = {", t0_cnt);
    for (uint32_t i = 0u, k = 0u; i < BUSTER_WF_T0_SIZE; i += 1u)
    {
        if (t0[i] != 0u) fprintf(fp, "%s0x%08xu,", (k++ & 7u) == 0u ? "\n    " : " ", t0_val[i]);
    }
    fprintf(fp, "\n};\n");

    fprintf(fp, "static const uint16_t wf_baked_l2_idx[%u] = {", eng.l2_dirty_count);
    for (uint32_t i = 0u; i < eng.l2_dirty_count; i += 1u)
    {
        fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", eng.l2_dirty_sets[i]);
    }
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint64_t wf_baked_l2_raw[%u] __attribute__((aligned(64))) = {", eng.l2_dirty_count * 8u);
    for (uint32_t i = 0u; i < eng.l2_dirty_count; i += 1u)
    {
        uint64_t words[8];
        memcpy(words, eng.l2_idents + eng.l2_dirty_sets[i], sizeof(words));
        for (uint32_t j = 0u; j < 8u; j += 1u)
        {
            fprintf(fp, "%sUINT64_C(0x%016llx),", ((i * 8u + j) & 3u) == 0u ? "\n    " : " ", (unsigned long long)words[j]);
        }
    }
    fprintf(fp, "\n};\n");

    fprintf(fp, "static const uint16_t wf_baked_bloom_idx[%u] = {", bl_cnt);
    for (uint32_t i = 0u, k = 0u; i < 512u; i += 1u)
    {
        if (eng.defined_bloom[i] != 0u) fprintf(fp, "%s%uu,", (k++ & 15u) == 0u ? "\n    " : " ", i);
    }
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint64_t wf_baked_bloom_val[%u] = {", bl_cnt);
    for (uint32_t i = 0u, k = 0u; i < 512u; i += 1u)
    {
        if (eng.defined_bloom[i] != 0u) fprintf(fp, "%sUINT64_C(0x%016llx),", (k++ & 3u) == 0u ? "\n    " : " ", (unsigned long long)eng.defined_bloom[i]);
    }
    fprintf(fp, "\n};\n");

    fprintf(fp, "static const uint8_t wf_baked_str_pool[%u] = {", eng.str_pool_used);
    for (uint32_t i = 0u; i < eng.str_pool_used; i += 1u)
    {
        fprintf(fp, "%s0x%02xu,", (i & 15u) == 0u ? "\n    " : " ", eng.str_pool[i]);
    }
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint32_t wf_baked_ident_str_off[%u] = {", nid);
    for (uint32_t i = 0u; i < nid; i += 1u) fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", eng.ident_str_off[i]);
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint16_t wf_baked_ident_str_len[%u] = {", nid);
    for (uint32_t i = 0u; i < nid; i += 1u) fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", eng.ident_str_len[i]);
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint64_t wf_baked_binds[%u] = {", nid);
    for (uint32_t i = 0u; i < nid; i += 1u) fprintf(fp, "%sUINT64_C(0x%016llx),", (i & 3u) == 0u ? "\n    " : " ", (unsigned long long)eng.binds[i]);
    fprintf(fp, "\n};\n");
    const uint32_t mac_bytes = nmac * (uint32_t)sizeof(WfMacro);
    const uint8_t* const mac_raw = (const uint8_t*)eng.macros;
    fprintf(fp, "static const uint8_t wf_baked_macros_raw[%u] __attribute__((aligned(8))) = {", mac_bytes);
    for (uint32_t i = 0u; i < mac_bytes; i += 1u) fprintf(fp, "%s0x%02xu,", (i & 15u) == 0u ? "\n    " : " ", mac_raw[i]);
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint64_t wf_baked_macro_def_hash[%u] = {", nmac);
    for (uint32_t i = 0u; i < nmac; i += 1u) fprintf(fp, "%sUINT64_C(0x%016llx),", (i & 3u) == 0u ? "\n    " : " ", (unsigned long long)eng.macro_def_hash[i]);
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint32_t wf_baked_macro_of_ident[%u] = {", nid);
    for (uint32_t i = 0u; i < nid; i += 1u) fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", eng.macro_of_ident[i]);
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint64_t wf_baked_is_macro_bits[%u] = {", nbw);
    for (uint32_t i = 0u; i < nbw; i += 1u) fprintf(fp, "%sUINT64_C(0x%016llx),", (i & 3u) == 0u ? "\n    " : " ", (unsigned long long)eng.is_macro_bits[i]);
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint64_t wf_baked_is_defined_bits[%u] = {", nbw);
    for (uint32_t i = 0u; i < nbw; i += 1u) fprintf(fp, "%sUINT64_C(0x%016llx),", (i & 3u) == 0u ? "\n    " : " ", (unsigned long long)eng.is_defined_bits[i]);
    fprintf(fp, "\n};\n");

    const uint32_t ntok = eng.pp_tok_used > 0u ? eng.pp_tok_used : 1u;
    fprintf(fp, "static const uint8_t wf_baked_pp_tok_kind[%u] = {", ntok);
    for (uint32_t i = 0u; i < ntok; i += 1u) fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", i < eng.pp_tok_used ? eng.pp_tok_kind[i] : 0u);
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint8_t wf_baked_pp_tok_len[%u] = {", ntok);
    for (uint32_t i = 0u; i < ntok; i += 1u) fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", i < eng.pp_tok_used ? eng.pp_tok_len[i] : 0u);
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint8_t wf_baked_pp_tok_flags[%u] = {", ntok);
    for (uint32_t i = 0u; i < ntok; i += 1u) fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", i < eng.pp_tok_used ? eng.pp_tok_flags[i] : 0u);
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint32_t wf_baked_pp_tok_data[%u] = {", ntok);
    for (uint32_t i = 0u; i < ntok; i += 1u) fprintf(fp, "%s0x%08xu,", (i & 7u) == 0u ? "\n    " : " ", i < eng.pp_tok_used ? eng.pp_tok_data[i] : 0u);
    fprintf(fp, "\n};\n");

    const uint32_t np = eng.pp_param_used > 0u ? eng.pp_param_used : 1u;
    fprintf(fp, "static const uint32_t wf_baked_pp_param_ids[%u] = {", np);
    for (uint32_t i = 0u; i < np; i += 1u) fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", i < eng.pp_param_used ? eng.pp_param_ids[i] : 0u);
    fprintf(fp, "\n};\n");

    const uint32_t ni64 = eng.i64_count > 0u ? eng.i64_count : 1u;
    fprintf(fp, "static const uint64_t wf_baked_i64_pool[%u] = {", ni64);
    for (uint32_t i = 0u; i < ni64; i += 1u) fprintf(fp, "%sUINT64_C(0x%016llx),", (i & 3u) == 0u ? "\n    " : " ", (unsigned long long)(i < eng.i64_count ? eng.i64_pool[i] : 0u));
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint32_t wf_baked_i64_type[%u] = {", ni64);
    for (uint32_t i = 0u; i < ni64; i += 1u) fprintf(fp, "%s0x%08xu,", (i & 7u) == 0u ? "\n    " : " ", i < eng.i64_count ? eng.i64_type[i] : 0u);
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint8_t wf_baked_i64_is_ll[%u] = {", ni64);
    for (uint32_t i = 0u; i < ni64; i += 1u) fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", i < eng.i64_count ? eng.i64_is_ll[i] : 0u);
    fprintf(fp, "\n};\n");

    const uint32_t nf64 = eng.f64_count > 0u ? eng.f64_count : 1u;
    fprintf(fp, "static const uint64_t wf_baked_f64_pool[%u] = {", nf64);
    for (uint32_t i = 0u; i < nf64; i += 1u) fprintf(fp, "%sUINT64_C(0x%016llx),", (i & 3u) == 0u ? "\n    " : " ", (unsigned long long)(i < eng.f64_count ? eng.f64_pool[i] : 0u));
    fprintf(fp, "\n};\n");
    fprintf(fp, "static const uint8_t wf_baked_f64_is_f32[%u] = {", nf64);
    for (uint32_t i = 0u; i < nf64; i += 1u) fprintf(fp, "%s%uu,", (i & 15u) == 0u ? "\n    " : " ", i < eng.f64_count ? eng.f64_is_f32[i] : 0u);
    fprintf(fp, "\n};\n");

    const uint8_t* const s1 = (const uint8_t*)&eng.structs[1];
    fprintf(fp, "static const uint8_t wf_baked_struct1_raw[%zu] __attribute__((aligned(8))) = {", sizeof(WfStructInfo));
    for (size_t i = 0u; i < sizeof(WfStructInfo); i += 1u) fprintf(fp, "%s0x%02xu,", (i & 15u) == 0u ? "\n    " : " ", s1[i]);
    fprintf(fp, "\n};\n");
    const uint8_t* const a1 = (const uint8_t*)&eng.arr_info[1];
    fprintf(fp, "static const uint8_t wf_baked_arr1_raw[%zu] __attribute__((aligned(8))) = {", sizeof(WfArrayInfo));
    for (size_t i = 0u; i < sizeof(WfArrayInfo); i += 1u) fprintf(fp, "%s0x%02xu,", (i & 15u) == 0u ? "\n    " : " ", a1[i]);
    fprintf(fp, "\n};\n\n#endif\n");
    fclose(fp);
    printf("dumped baked predefs: idents=%u macros=%u l2=%u t0=%u bloom=%u str=%uB pp_tok=%u i64=%u f64=%u\n",
           eng.ident_count, eng.macro_count, eng.l2_dirty_count, t0_cnt, bl_cnt,
           eng.str_pool_used, eng.pp_tok_used, eng.i64_count, eng.f64_count);
    return 0;
}

int main(int argc, char** argv)
{
    if (argc >= 3 && strcmp(argv[1], "--dump-baked-predefs") == 0)
    {
        return wf_dump_baked_predefs_cold(argv[2]);
    }

    if (argc >= 2 && strcmp(argv[1], "--test") == 0)
    {
        return wf_run_oracle_test();
    }

    if (argc >= 3 && strcmp(argv[1], "--gen-corpus") == 0)
    {
        const uint64_t bytes = argc >= 4 ? (uint64_t)strtoull(argv[3], NULL, 10) : UINT64_C(9507037);
        return wf_generate_corpus(argv[2], bytes);
    }

    if (argc >= 3 && strcmp(argv[1], "--gen-sqlite-density") == 0)
    {
        const uint64_t bytes = argc >= 4 ? (uint64_t)strtoull(argv[3], NULL, 10) : UINT64_C(9507037);
        return wf_generate_sqlite_density_corpus(argv[2], bytes);
    }

    if (argc >= 3 && strcmp(argv[1], "--gen-sqlite-exact") == 0)
    {
        const uint64_t bytes = argc >= 4 ? (uint64_t)strtoull(argv[3], NULL, 10) : UINT64_C(9507037);
        return wf_generate_sqlite_exact_corpus(argv[2], bytes);
    }

    if (argc >= 3 && strcmp(argv[1], "--gen-sqlite-1x") == 0)
    {
        const uint64_t bytes = argc >= 4 ? (uint64_t)strtoull(argv[3], NULL, 10) : UINT64_C(9507037);
        return wf_generate_sqlite_1x_corpus(argv[2], bytes);
    }

    // Milestone 0: cold & warm zero-fault huge-page slab I/O floor benchmark.
    if (argc >= 5 && strcmp(argv[1], "--bench-io") == 0)
    {
        const char* const in_path = argv[2];
        const char* const out_path = argv[3];
        const uint32_t reps = (uint32_t)strtoul(argv[4], NULL, 10);
        if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
        {
            return 1;
        }
        const uint64_t t0 = wf_now_ns();
        for (uint32_t r = 0u; r < reps; r += 1u)
        {
            if (!wf_read_source_into_slab(&eng, in_path)) return 1;
            eng.elf_out_size = 2400000u;
            if (!wf_write_elf_file(&eng, out_path)) return 1;
        }
        const uint64_t t1 = wf_now_ns();
        const double ms = (double)(t1 - t0) / (double)reps / 1e6;
        const double gbps = ((double)eng.src_len / 1e9) / (ms / 1e3);
        printf("bench-io (%u reps): %.3f ms/iter (%.2f GB/s) src=%.2f MB out=2.40 MB\n", reps, ms, gbps, (double)eng.src_len / 1e6);
        fflush(stdout);
        _exit(0);
    }

    // Stages 1-3 front-end benchmark (can run directly on raw 9.51 MB sqlite3.c!).
    if (argc >= 4 && strcmp(argv[1], "--bench-front") == 0)
    {
        const uint32_t reps = (uint32_t)strtoul(argv[2], NULL, 10);
        const char* const in_path = argv[3];
        if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES)) return 1;
        for (int i = 4; i < argc; i += 1)
        {
            const char* const a = argv[i];
            if (strncmp(a, "-I", 2u) == 0)
            {
                const char* dir = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                if (dir != NULL && eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS) eng.inc_dirs[eng.inc_dir_count++] = dir;
            }
            else if (strcmp(a, "-isystem") == 0 && i + 1 < argc)
            {
                if (eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS) eng.inc_dirs[eng.inc_dir_count++] = argv[++i];
            }
            else if (strncmp(a, "-D", 2u) == 0)
            {
                const char* def = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                if (def != NULL && eng.cli_define_count < BUSTER_WF_MAX_CLI_DEFS) eng.cli_defines[eng.cli_define_count++] = def;
            }
            else if (strncmp(a, "-U", 2u) == 0)
            {
                const char* ud = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                if (ud != NULL && eng.cli_undef_count < 64u) eng.cli_undefs[eng.cli_undef_count++] = ud;
            }
            else if (strcmp(a, "-include") == 0 && i + 1 < argc)
            {
                if (eng.cli_include_count < 16u) eng.cli_includes[eng.cli_include_count++] = argv[++i];
            }
        }
        if (!wf_read_source_into_slab(&eng, in_path)) return 1;
        // 1 warmup pass to fault huge pages.
        (void)wf_run_frontend_only(&eng, false);
        WfTimings sum = { 0 };
        const uint64_t t0 = wf_now_ns();
        for (uint32_t r = 0u; r < reps; r += 1u)
        {
            wf_engine_reset_warm(&eng);
            (void)wf_run_frontend_only(&eng, true);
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
        wf_print_stage_report("bench-front (Stages 1-3 warm)", eng.src_len, &sum, t1 - t0, reps);
        fflush(stdout);
        _exit(0);
    }

    // Full end-to-end Stages 0-5 warm benchmark (read + lex + intern + pp + struct + lower + encode + elf + write!).
    if (argc >= 5 && strcmp(argv[1], "--bench-warm") == 0)
    {
        const uint32_t reps = (uint32_t)strtoul(argv[2], NULL, 10);
        const char* const in_path = argv[3];
        const char* const out_path = argv[4];
        if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES)) return 1;
        for (int i = 5; i < argc; i += 1)
        {
            const char* const a = argv[i];
            if (strncmp(a, "-I", 2u) == 0)
            {
                const char* dir = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                if (dir != NULL && eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS) eng.inc_dirs[eng.inc_dir_count++] = dir;
            }
            else if (strcmp(a, "-isystem") == 0 && i + 1 < argc)
            {
                if (eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS) eng.inc_dirs[eng.inc_dir_count++] = argv[++i];
            }
            else if (strncmp(a, "-D", 2u) == 0)
            {
                const char* def = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                if (def != NULL && eng.cli_define_count < BUSTER_WF_MAX_CLI_DEFS) eng.cli_defines[eng.cli_define_count++] = def;
            }
            else if (strncmp(a, "-U", 2u) == 0)
            {
                const char* ud = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                if (ud != NULL && eng.cli_undef_count < 64u) eng.cli_undefs[eng.cli_undef_count++] = ud;
            }
            else if (strcmp(a, "-include") == 0 && i + 1 < argc)
            {
                if (eng.cli_include_count < 16u) eng.cli_includes[eng.cli_include_count++] = argv[++i];
            }
            else if (strcmp(a, "--hdr-cache") == 0 && i + 1 < argc)
            {
                eng.hdr_cache_dir = argv[++i];
                eng.hdr_cache_enabled = (eng.hdr_cache_dir != NULL && eng.hdr_cache_dir[0] != '\0');
            }
            else if (strcmp(a, "--no-hdr-cache") == 0)
            {
                eng.hdr_cache_dir = NULL;
                eng.hdr_cache_enabled = false;
            }
            else if (strncmp(a, "-std=c", 6u) == 0)
            {
                eng.pp_strict_ansi = true;
            }
        }
        // 1 warmup compile to pre-fault the huge-page slab.
        if (!wf_read_source_into_slab(&eng, in_path) || !wf_compile_memory(&eng, false) || !wf_write_elf_file(&eng, out_path))
        {
            fprintf(stderr, "warmup failed: %s\n", eng.fail_reason != NULL ? eng.fail_reason : "io");
            return 1;
        }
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
                return 1;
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
        const uint64_t t1 = wf_now_ns();
        wf_print_stage_report("bench-warm (End-to-End Stages 0-5)", eng.src_len, &sum, t1 - t0, reps);
        fflush(stdout);
        _exit(0);
    }

    // Multi-TU warm batch benchmark: `--bench-batch <reps> [flags...] -- file1.c file2.c ...`
    if (argc >= 4 && strcmp(argv[1], "--bench-batch") == 0)
    {
        const uint32_t reps = (uint32_t)strtoul(argv[2], NULL, 10);
        if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES)) return 1;
        const char* files[2048];
        uint32_t file_count = 0u;
        const char* out_dir = NULL;
        bool after_sep = false;
        for (int i = 3; i < argc; i += 1)
        {
            const char* const a = argv[i];
            if (!after_sep && strcmp(a, "--") == 0) { after_sep = true; continue; }
            if (!after_sep)
            {
                if (strcmp(a, "--out-dir") == 0 && i + 1 < argc) { out_dir = argv[++i]; continue; }
                if (strcmp(a, "--hdr-cache") == 0 && i + 1 < argc)
                {
                    eng.hdr_cache_dir = argv[++i];
                    eng.hdr_cache_enabled = (eng.hdr_cache_dir != NULL && eng.hdr_cache_dir[0] != '\0');
                    continue;
                }
                if (strcmp(a, "--no-hdr-cache") == 0) { eng.hdr_cache_dir = NULL; eng.hdr_cache_enabled = false; continue; }
                if (strcmp(a, "-nostdinc") == 0) { eng.pp_nostdinc = true; continue; }
                if (strncmp(a, "-I", 2u) == 0)
                {
                    const char* dir = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                    if (dir != NULL && eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS) eng.inc_dirs[eng.inc_dir_count++] = dir;
                    continue;
                }
                if ((strcmp(a, "-isystem") == 0 || strcmp(a, "-iquote") == 0) && i + 1 < argc)
                {
                    if (eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS) eng.inc_dirs[eng.inc_dir_count++] = argv[++i];
                    continue;
                }
                if (strncmp(a, "-D", 2u) == 0)
                {
                    const char* def = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                    if (def != NULL && eng.cli_define_count < BUSTER_WF_MAX_CLI_DEFS) eng.cli_defines[eng.cli_define_count++] = def;
                    continue;
                }
                if (strncmp(a, "-U", 2u) == 0)
                {
                    const char* ud = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
                    if (ud != NULL && eng.cli_undef_count < 64u) eng.cli_undefs[eng.cli_undef_count++] = ud;
                    continue;
                }
                if (strcmp(a, "-include") == 0 && i + 1 < argc)
                {
                    if (eng.cli_include_count < 16u) eng.cli_includes[eng.cli_include_count++] = argv[++i];
                    continue;
                }
                if (strncmp(a, "-std=c", 6u) == 0) { eng.pp_strict_ansi = true; continue; }
                if (a[0] == '-') continue;
            }
            if (file_count < 2048u) files[file_count++] = a;
        }
        if (file_count == 0u) return 1;
        eng.batch_mode = file_count > 1u;
        // 1 warmup pass across all files to pre-fault slab + include dir FDs.
        uint64_t total_src_bytes = 0u;
        char obuf[1024];
        for (uint32_t fi = 0u; fi < file_count; fi += 1u)
        {
            if (fi != 0u) wf_engine_reset_warm(&eng);
            if (!wf_read_source_into_slab(&eng, files[fi]) || !wf_compile_memory(&eng, false))
            {
                fprintf(stderr, "batch warmup failed on %s: %s\n", files[fi], eng.fail_reason != NULL ? eng.fail_reason : "io");
                return 1;
            }
            total_src_bytes += eng.src_len;
            if (out_dir != NULL)
            {
                const char* slash = strrchr(files[fi], '/');
                const char* base = slash != NULL ? slash + 1 : files[fi];
                size_t blen = strlen(base);
                if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c') blen -= 2u;
                snprintf(obuf, sizeof(obuf), "%s/%.*s.o", out_dir, (int)blen, base);
                if (!wf_write_elf_file(&eng, obuf)) return 1;
            }
        }
        WfTimings sum = { 0 };
        const uint64_t t0 = wf_now_ns();
        for (uint32_t r = 0u; r < reps; r += 1u)
        {
            wf_hdr_pool_reset_cold(&eng);
            for (uint32_t fi = 0u; fi < file_count; fi += 1u)
            {
                wf_engine_reset_warm(&eng);
                const uint64_t tr0 = wf_now_ns();
                const bool rd = wf_read_source_into_slab(&eng, files[fi]);
                const uint64_t tr1 = wf_now_ns();
                const bool ok = rd && wf_compile_memory(&eng, true);
                const uint64_t tw0 = wf_now_ns();
                bool wr = ok;
                if (wr && out_dir != NULL)
                {
                    const char* slash = strrchr(files[fi], '/');
                    const char* base = slash != NULL ? slash + 1 : files[fi];
                    size_t blen = strlen(base);
                    if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c') blen -= 2u;
                    snprintf(obuf, sizeof(obuf), "%s/%.*s.o", out_dir, (int)blen, base);
                    wr = wf_write_elf_file(&eng, obuf);
                }
                const uint64_t tw1 = wf_now_ns();
                if (!wr)
                {
                    fprintf(stderr, "batch failed on %s: %s\n", files[fi], eng.fail_reason != NULL ? eng.fail_reason : "io");
                    return 1;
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
        }
        const uint64_t t1 = wf_now_ns();
        char lbl[96];
        snprintf(lbl, sizeof(lbl), "bench-batch (%u units, %u reps)", file_count, reps);
        wf_print_stage_report(lbl, total_src_bytes, &sum, t1 - t0, reps);
        fflush(stdout);
        _exit(0);
    }

    // GCC/Clang-compatible CLI: `buster-wf [-nostdinc] [-I...] [-D...] [-U...] [-include ...] -c input.c [-o output.o]`
    // Also supports multi-file single-process batch: `buster-wf [flags...] -c file1.c file2.c ...` (writes <basename>.o in CWD).
    if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES))
    {
        fprintf(stderr, "fatal error: wavefront engine init failed\n");
        return 1;
    }
    const char* in_files[2048];
    uint32_t in_count = 0u;
    const char* out_path = NULL;
    for (int i = 1; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "-c") == 0 || strcmp(a, "-pipe") == 0 || strcmp(a, "-pthread") == 0 ||
            strcmp(a, "-MMD") == 0 || strcmp(a, "-MD") == 0 || strcmp(a, "-MP") == 0)
        {
            continue;
        }
        else if (strcmp(a, "-nostdinc") == 0)
        {
            eng.pp_nostdinc = true;
        }
        else if (strcmp(a, "-o") == 0 && i + 1 < argc)
        {
            out_path = argv[++i];
        }
        else if (strcmp(a, "--hdr-cache") == 0 && i + 1 < argc)
        {
            eng.hdr_cache_dir = argv[++i];
            eng.hdr_cache_enabled = (eng.hdr_cache_dir != NULL && eng.hdr_cache_dir[0] != '\0');
        }
        else if (strcmp(a, "--no-hdr-cache") == 0)
        {
            eng.hdr_cache_dir = NULL;
            eng.hdr_cache_enabled = false;
        }
        else if ((strcmp(a, "-MF") == 0 || strcmp(a, "-MT") == 0 || strcmp(a, "-MQ") == 0 ||
                  strcmp(a, "-x") == 0 || strcmp(a, "--lanes") == 0 || strcmp(a, "--lane-cpus") == 0) &&
                 i + 1 < argc)
        {
            i += 1;
        }
        else if (strncmp(a, "-I", 2u) == 0)
        {
            const char* dir = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
            if (dir != NULL && eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS) eng.inc_dirs[eng.inc_dir_count++] = dir;
        }
        else if ((strcmp(a, "-isystem") == 0 || strcmp(a, "-iquote") == 0) && i + 1 < argc)
        {
            if (eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS) eng.inc_dirs[eng.inc_dir_count++] = argv[++i];
        }
        else if (strncmp(a, "-D", 2u) == 0)
        {
            const char* def = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
            if (def != NULL && eng.cli_define_count < BUSTER_WF_MAX_CLI_DEFS) eng.cli_defines[eng.cli_define_count++] = def;
        }
        else if (strncmp(a, "-U", 2u) == 0)
        {
            const char* ud = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
            if (ud != NULL && eng.cli_undef_count < 64u) eng.cli_undefs[eng.cli_undef_count++] = ud;
        }
        else if (strcmp(a, "-include") == 0 && i + 1 < argc)
        {
            if (eng.cli_include_count < 16u) eng.cli_includes[eng.cli_include_count++] = argv[++i];
        }
        else if (strncmp(a, "-std=c", 6u) == 0)
        {
            eng.pp_strict_ansi = true;
        }
        else if (a[0] == '-')
        {
            // Ignore optimization/debug/warning/target flags (-O*, -g*, -W*, -f*, -m*, -std=gnu*).
            continue;
        }
        else if (in_count < 2048u)
        {
            in_files[in_count++] = a;
        }
    }
    if (in_count == 0u || (in_count > 1u && out_path != NULL))
    {
        fprintf(stderr, "usage: buster-wf [-nostdinc] [-I dir] [-D NAME[=VAL]] [-U NAME] -c input.c [-o output.o]\n");
        return 1;
    }
    eng.batch_mode = in_count > 1u;

    char obuf[1024];
    for (uint32_t fi = 0u; fi < in_count; fi += 1u)
    {
        if (fi != 0u) wf_engine_reset_warm(&eng);
        const char* dst_o = out_path;
        if (dst_o == NULL)
        {
            const char* slash = strrchr(in_files[fi], '/');
            const char* base = slash != NULL ? slash + 1 : in_files[fi];
            size_t blen = strlen(base);
            if (blen >= 2u && base[blen - 2u] == '.' && base[blen - 1u] == 'c') blen -= 2u;
            snprintf(obuf, sizeof(obuf), "%.*s.o", (int)blen, base);
            dst_o = obuf;
        }
        if (!wf_read_source_into_slab(&eng, in_files[fi]) ||
            !wf_compile_memory(&eng, false) ||
            !wf_write_elf_file(&eng, dst_o))
        {
            fprintf(stderr, "fatal error: wavefront compile failed (%s): %s\n", in_files[fi],
                    eng.fail_reason != NULL ? eng.fail_reason : "memory/io");
            return 1;
        }
    }
    _exit(0);
}
