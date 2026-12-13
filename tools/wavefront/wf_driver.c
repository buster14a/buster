// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Lean standalone Wavefront Engine driver, Milestone 0/1 benchmark harness & Clang oracle test suite.
#define _GNU_SOURCE
#include "buster/compiler/c_wavefront.c"
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>

static WfEngine eng;
static WfCensus g_census;
static WfRecorder g_rec;
static WfPerfStages g_perf_stages;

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
        "int wf_test_main(void) {\n"
        "    int a = arith_precedence(19, 5, 7);\n"
        "    int b = loops_and_structs(15);\n"
        "    int c = pointers_and_calls(3, 11);\n"
        "    int d = helper6(100, 30, 10, 4, 5, 2);\n"
        "    int e = address_of_parens(7);\n"
        "    return a ^ (b * 3) ^ (c * 5) ^ d ^ (e * 7);\n"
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
    if (rc != 0) return 1;

    // M0 Test 2: > 32,768 floating-point literals must fail explicitly with eng.fail_reason (never silently drop).
    {
        FILE* const ff = fopen("/tmp/wf_test_fp33k.c", "wb");
        if (ff == NULL) return 1;
        fputs("double wf_fp33k(void) {\n    double s = 0.0;\n", ff);
        for (uint32_t i = 0u; i < 33000u; i += 1u)
        {
            fprintf(ff, "    s += %u.5;\n", i + 1u);
        }
        fputs("    return s;\n}\n", ff);
        fclose(ff);

        if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES)) return 1;
        const bool rd = wf_read_source_into_slab(&eng, "/tmp/wf_test_fp33k.c");
        const bool ok = rd && wf_compile_memory(&eng, false);
        const bool failed_cleanly = !ok && eng.failed && eng.fail_reason != NULL && eng.fail_reason[0] != '\0';
        printf("wf_test_fp33k_cap: ok=%d failed=%d reason=\"%s\"\n",
               ok ? 1 : 0, eng.failed ? 1 : 0, eng.fail_reason != NULL ? eng.fail_reason : "(null)");
        wf_engine_destroy(&eng);
        if (!failed_cleanly)
        {
            fprintf(stderr, "FAIL: >32768 float literals did not fail cleanly with fail_reason\n");
            return 1;
        }
    }

    // M0 Test 3: Tile-straddling __LINE__ inside macros must produce bit-identical .o across
    // base_target 4,096 / 24,576 / 49,152 and match clang -O2 execution exactly!
    {
        FILE* const lf = fopen("/tmp/wf_test_tile_line.c", "wb");
        if (lf == NULL) return 1;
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

        FILE* const lh = fopen("/tmp/wf_test_tile_line_harness.c", "wb");
        if (lh == NULL) return 1;
        fputs("#include <stdio.h>\nint wf_tile_line_main(void);\n"
              "int main(void) { printf(\"%d\\n\", wf_tile_line_main()); return 0; }\n",
              lh);
        fclose(lh);

        static const uint32_t targets[3] = { 4096u, 24576u, 49152u };
        static const char* const opaths[3] = {
            "/tmp/wf_test_tile_line_4k.o",
            "/tmp/wf_test_tile_line_24k.o",
            "/tmp/wf_test_tile_line_48k.o",
        };
        for (uint32_t ti = 0u; ti < 3u; ti += 1u)
        {
            if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES)) return 1;
            eng.tile_target = targets[ti];
            if (!wf_read_source_into_slab(&eng, "/tmp/wf_test_tile_line.c") ||
                !wf_compile_memory(&eng, false) ||
                !wf_write_elf_file(&eng, opaths[ti]))
            {
                fprintf(stderr, "tile_line compile failed at target=%u: %s\n",
                        targets[ti], eng.fail_reason != NULL ? eng.fail_reason : "io");
                wf_engine_destroy(&eng);
                return 1;
            }
            wf_engine_destroy(&eng);
        }
        const int lrc = system(
            "cmp /tmp/wf_test_tile_line_4k.o /tmp/wf_test_tile_line_24k.o && "
            "cmp /tmp/wf_test_tile_line_24k.o /tmp/wf_test_tile_line_48k.o && "
            "clang -O2 /tmp/wf_test_tile_line.c /tmp/wf_test_tile_line_harness.c -o /tmp/wf_line_ref && "
            "clang -O2 /tmp/wf_test_tile_line_4k.o /tmp/wf_test_tile_line_harness.c -o /tmp/wf_line_got && "
            "r1=$(/tmp/wf_line_ref) && r2=$(/tmp/wf_line_got) && "
            "echo \"wf_tile_line_main: clang=$r1 wavefront=$r2 (4k==24k==48k bit-identical)\" && test \"$r1\" = \"$r2\"");
        if (lrc != 0)
        {
            fprintf(stderr, "FAIL: tile-straddling __LINE__ invariance check failed\n");
            return 1;
        }
    }
    return 0;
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
        while (id_ht[slot] != 0u) slot = (slot + 1u) & 1023u;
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
    printf("dumped baked predefs: idents=%u macros=%u t1=%u l2=%u bloom=%u str=%uB pp_tok=%u i64=%u f64=%u\n",
           eng.ident_count, eng.macro_count, eng.t1_used, eng.l2_dirty_count, bl_cnt,
           eng.str_pool_used, eng.pp_tok_used, eng.i64_count, eng.f64_count);
    return 0;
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
        if (c->stmt_by_kind[i] != 0u) printf(" %s=%llu", g_wf_stmt_names[i], (unsigned long long)c->stmt_by_kind[i]);
    }
    printf("\n");

    printf("2. records: total=%llu cold=%llu (%.2f%%)\n   by_ev:",
           (unsigned long long)c->rec_total, (unsigned long long)c->rec_cold, cold_pct);
    for (uint32_t i = 0u; i < WF_REV_COUNT; i += 1u)
    {
        if (c->rec_by_ev[i] != 0u) printf(" %s=%llu", g_wf_ev_names[i], (unsigned long long)c->rec_by_ev[i]);
    }
    printf("\n   by_ty:");
    for (uint32_t i = 0u; i < WF_CTY_COUNT; i += 1u)
    {
        if (c->rec_by_ty[i] != 0u) printf(" %s=%llu", g_wf_ty_names[i], (unsigned long long)c->rec_by_ty[i]);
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
        if (c->call_arg_forms[i] != 0u) printf(" %s=%llu", g_wf_form_names[i], (unsigned long long)c->call_arg_forms[i]);
    }
    printf("\n");

    printf("4. members: dot=%llu arrow=%llu bf_load=%llu bf_store=%llu off0=%llu disp8=%llu disp32=%llu\n",
           (unsigned long long)c->memb_dot, (unsigned long long)c->memb_arrow,
           (unsigned long long)c->memb_bf_load, (unsigned long long)c->memb_bf_store,
           (unsigned long long)c->memb_off_zero, (unsigned long long)c->memb_off_disp8,
           (unsigned long long)c->memb_off_disp32);

    uint64_t mac_tot = 0u;
    for (uint32_t i = 0u; i < WF_CMAC_COUNT; i += 1u) mac_tot += c->mac_stops[i];
    printf("5. macros: total_stops=%llu toks_out=%llu\n   by_plan:",
           (unsigned long long)mac_tot, (unsigned long long)c->mac_toks_out);
    for (uint32_t i = 0u; i < WF_CMAC_COUNT; i += 1u)
    {
        if (c->mac_stops[i] != 0u) printf(" %s=%llu", g_wf_mac_names[i], (unsigned long long)c->mac_stops[i]);
    }
    printf("\n");

    uint64_t dir_tot = 0u;
    for (uint32_t i = 0u; i < WF_CDIR_COUNT; i += 1u) dir_tot += c->dir_lines[i];
    printf("6. directives: total=%llu skip_bytes=%llu skip_lines=%llu\n   by_kind:",
           (unsigned long long)dir_tot, (unsigned long long)c->skip_group_bytes, (unsigned long long)c->skip_group_lines);
    for (uint32_t i = 0u; i < WF_CDIR_COUNT; i += 1u)
    {
        if (c->dir_lines[i] != 0u) printf(" %s=%llu", g_wf_dir_names[i], (unsigned long long)c->dir_lines[i]);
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
}

static bool wf_write_census_json(const WfCensus* c, const char* path)
{
    FILE* const fp = fopen(path, "wb");
    if (fp == NULL) return false;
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
    fprintf(fp, "  \"idioms\": {\"stmt_expr\":%llu,\"comp_lit\":%llu,\"switch\":%llu,\"case_range\":%llu,\"goto\":%llu,\"comp_goto\":%llu,\"asm\":%llu,\"va_arg\":%llu,\"i128\":%llu,\"ldouble\":%llu,\"vec\":%llu,\"static_local\":%llu,\"local_type\":%llu,\"atomic\":%llu,\"bf_assign\":%llu}\n",
            (unsigned long long)c->idiom_stmt_expr, (unsigned long long)c->idiom_comp_lit,
            (unsigned long long)c->idiom_switch, (unsigned long long)c->idiom_case_range,
            (unsigned long long)c->idiom_goto, (unsigned long long)c->idiom_computed_goto,
            (unsigned long long)c->idiom_inline_asm, (unsigned long long)c->idiom_va_arg,
            (unsigned long long)c->idiom_i128, (unsigned long long)c->idiom_ldouble,
            (unsigned long long)c->idiom_vec, (unsigned long long)c->idiom_static_local,
            (unsigned long long)c->idiom_local_type, (unsigned long long)c->idiom_atomic,
            (unsigned long long)c->idiom_bf_assign);
    fprintf(fp, "}\n");
    fclose(fp);
    return true;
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
    memset(ps, 0, sizeof(*ps));
    for (uint32_t i = 0u; i < BUSTER_WF_PERF_MAX_EVENTS; i += 1u) ps->fds[i] = -1;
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
            for (uint32_t j = 0u; j < i; j += 1u) close(ps->fds[j]);
            ps->fds[0] = -1;
            return false;
        }
        ps->fds[i] = fd;
    }
    ioctl(ps->fds[0], PERF_EVENT_IOC_RESET, PERF_IOC_FLAG_GROUP);
    ioctl(ps->fds[0], PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP);
    uint64_t buf[3u + BUSTER_WF_PERF_MAX_EVENTS];
    const size_t want = (size_t)(3u + count) * sizeof(uint64_t);
    if ((size_t)read(ps->fds[0], buf, want) != want)
    {
        for (uint32_t j = 0u; j < count; j += 1u) close(ps->fds[j]);
        ps->fds[0] = -1;
        return false;
    }
    ps->prev_enabled = buf[1];
    ps->prev_running = buf[2];
    for (uint32_t i = 0u; i < count; i += 1u) ps->prev_val[i] = buf[3u + i];
    ps->active = true;
    return true;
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
    if (argc < 5)
    {
        fprintf(stderr, "usage: buster-wf --perf-stages <reps> <in.c> <out.o> [flags...]\n");
        return 1;
    }
    const uint32_t reps = (uint32_t)strtoul(argv[2], NULL, 10);
    const char* const in_path = argv[3];
    const char* const out_path = argv[4];
    if (reps == 0u) return 1;
    if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES)) return 1;
    for (int i = 5; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "--tile-target") == 0 && i + 1 < argc)
        {
            eng.tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
        }
        else if (strcmp(a, "-nostdinc") == 0) eng.pp_nostdinc = true;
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
        else if (strncmp(a, "-std=c", 6u) == 0) eng.pp_strict_ansi = true;
    }

    // Warmup compile to pre-fault huge-page slab and warm page cache.
    if (!wf_read_source_into_slab(&eng, in_path) || !wf_compile_memory(&eng, false) || !wf_write_elf_file(&eng, out_path))
    {
        fprintf(stderr, "perf-stages warmup failed: %s\n", eng.fail_reason != NULL ? eng.fail_reason : "io");
        return 1;
    }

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
        return 1;
    }
    const uint64_t t0 = wf_now_ns();
    for (uint32_t r = 0u; r < reps; r += 1u)
    {
        wf_engine_reset_warm(&eng);
        if (!wf_read_source_into_slab(&eng, in_path) || !wf_compile_memory(&eng, false) || !wf_write_elf_file(&eng, out_path))
        {
            wf_perf_close_group(&g_perf_stages);
            return 1;
        }
    }
    const uint64_t t1 = wf_now_ns();
    {
        uint64_t buf[3u + 4u];
        if ((size_t)read(g_perf_stages.fds[0], buf, sizeof(buf)) == sizeof(buf))
        {
            const uint64_t en = buf[1] - g_perf_stages.prev_enabled;
            const uint64_t rn = buf[2] - g_perf_stages.prev_running;
            ref_run_pct = en > 0u ? (100.0 * (double)rn / (double)en) : 100.0;
            for (uint32_t i = 0u; i < 4u; i += 1u) ref_val[i] = buf[3u + i] - g_perf_stages.prev_val[i];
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
        return 1;
    }

    uint64_t vals[3][WF_STG_COUNT][4];
    double min_run_pct = ref_run_pct;
    bool pass_ok[3] = { false, false, false };
    uint64_t transitions = 0u;

    for (uint32_t p = 0u; p < 3u; p += 1u)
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
                return 1;
            }
        }
        eng.perf_stages = NULL;
        transitions = g_perf_stages.transitions / reps;
        for (uint32_t s = 0u; s < WF_STG_COUNT; s += 1u)
        {
            if (g_perf_stages.stage_enabled[s] > 0u)
            {
                const double rp = 100.0 * (double)g_perf_stages.stage_running[s] / (double)g_perf_stages.stage_enabled[s];
                if (rp < min_run_pct) min_run_pct = rp;
            }
            for (uint32_t e = 0u; e < 4u; e += 1u)
            {
                vals[p][s][e] = g_perf_stages.stage_val[s][e];
            }
        }
        wf_perf_close_group(&g_perf_stages);
        pass_ok[p] = true;
    }

    if (!pass_ok[0])
    {
        fprintf(stderr, "FAIL: pass 1 failed\n");
        return 1;
    }
    if (min_run_pct < 99.5)
    {
        fprintf(stderr, "FAIL: stage counters multiplexed (min_running=%.2f%% < 99.5%%)\n", min_run_pct);
        return 1;
    }

    printf("\nPass 1 (HW core, per-iter average, transitions/iter=%llu, min_running=%.2f%%):\n",
           (unsigned long long)transitions, min_run_pct);
    printf("%-11s %9s %9s %6s %9s %9s\n", "STAGE", "CYCLES_M", "INSNS_M", "IPC", "BRANCH_M", "BMISS_K");
    uint64_t sum0[4] = { 0 };
    for (uint32_t s = 0u; s < WF_STG_COUNT; s += 1u)
    {
        for (uint32_t e = 0u; e < 4u; e += 1u) sum0[e] += vals[0][s][e];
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
            for (uint32_t e = 0u; e < 4u; e += 1u) sum1[e] += vals[1][s][e];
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
            for (uint32_t e = 0u; e < 4u; e += 1u) sum2[e] += vals[2][s][e];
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

// ---------------------------------------------------------------------------
// --bench-restore (#4961 M2.6c): the preamble restore's kernel gate.
//
// Compiles a unit that holds only a preamble (`#include "syn_api.h"`), snapshots the per-unit state it
// leaves as byte ranges (overwrite, not a journal), and then:
//   1. checks that every unit compiled over the restored state (its preamble blanked to spaces) writes
//      the same object as a plain batch compile;
//   2. times reset plus restore alone, reset alone, and both batches end to end.
// ---------------------------------------------------------------------------
#define WF_PRE_MAX_RANGES 8192u
#define WF_PRE_SRC_BASE (UINT32_C(48) << 20)

typedef struct WfPreRange WfPreRange;
struct WfPreRange
{
    uint8_t* dst;
    uint32_t off;
    uint32_t len;
    const char* what;
};

typedef struct WfPreSnap WfPreSnap;
struct WfPreSnap
{
    WfPreRange ranges[WF_PRE_MAX_RANGES];
    uint32_t range_count;
    uint8_t* bytes;
    uint32_t bytes_used;
    uint32_t bytes_cap;
    uint32_t copy_bytes;
    uint32_t nid;
    uint32_t src_hwm;
    uint32_t epoch;
    bool overflow;
};

static void wf_pre_add(WfPreSnap* s, void* dst, size_t len, const char* what)
{
    if (len != 0u)
    {
        const size_t padded = (len + 63u) & ~(size_t)63u;
        if (s->range_count >= WF_PRE_MAX_RANGES || (size_t)s->bytes_used + padded > (size_t)s->bytes_cap)
        {
            s->overflow = true;
        }
        else
        {
            memcpy(s->bytes + s->bytes_used, dst, len);
            s->ranges[s->range_count] = (WfPreRange){
                .dst = (uint8_t*)dst,
                .off = s->bytes_used,
                .len = (uint32_t)len,
                .what = what,
            };
            s->range_count += 1u;
            s->bytes_used += (uint32_t)padded;
            s->copy_bytes += (uint32_t)len;
        }
    }
}

#define WF_PRE_FIELD(s, e, f) wf_pre_add((s), &(e)->f, sizeof((e)->f), #f)

// Refuses (returns a reason) when the preamble left work that a restore cannot stand for.
static const char* wf_pre_capture(WfEngine* e, WfPreSnap* s)
{
    const char* why = NULL;
    if (e->text_used != 0u || e->rodata_used != 0u || e->data_used != 0u || e->bss_used != 0u || e->tdata_used != 0u ||
        e->tbss_used != 0u)
    {
        why = "the preamble emitted section bytes";
    }
    else if (e->sym_count != 1u || e->reloc_count != 0u || e->data_reloc_count != 0u)
    {
        why = "the preamble made symbols or relocations";
    }
    else if (e->raw_bytes_count != 0u || e->pp_spill_head != e->pp_spill_tail || e->pp_deferred_macro || e->inc_depth != 0u ||
             e->pp_if_depth != 0u || e->pp_macro_sp != 0u)
    {
        why = "the preamble left pending preprocessor work";
    }
    else if (!e->batch_ident_persist || e->memb_dirty_count > 2048u || e->sym_dirty_count > 2048u || e->tag_dirty_count > 1024u)
    {
        why = "the engine is not in a reusable batch state";
    }
    if (why == NULL)
    {
        s->range_count = 0u;
        s->bytes_used = 0u;
        s->copy_bytes = 0u;
        s->overflow = false;
        const uint32_t nid = e->ident_count + 1u;
        const size_t bw = (size_t)((nid + 63u) >> 6) * sizeof(uint64_t);
        s->nid = nid;
        s->epoch = e->batch_ident_epoch;

        wf_pre_add(s, e->binds, (size_t)nid * sizeof(WfBind), "binds");
        wf_pre_add(s, e->ident_ty_extra, (size_t)nid, "ident_ty_extra");
        wf_pre_add(s, e->tag_struct_id, (size_t)nid * sizeof(uint32_t), "tag_struct_id");
        wf_pre_add(s, e->ident_sym_idx, (size_t)nid * sizeof(uint32_t), "ident_sym_idx");
        if (e->has_asm_renames) wf_pre_add(s, e->ident_asm_off, (size_t)nid * sizeof(uint32_t), "ident_asm_off");
        wf_pre_add(s, e->macro_of_ident, (size_t)nid * sizeof(uint16_t), "macro_of_ident");
        wf_pre_add(s, e->ident_mac_ver, (size_t)nid * sizeof(uint32_t), "ident_mac_ver");
        wf_pre_add(s, e->fn_proto_idx, (size_t)nid * sizeof(uint16_t), "fn_proto_idx");
        wf_pre_add(s, e->is_macro_bits, bw, "is_macro_bits");
        wf_pre_add(s, e->is_defined_bits, bw, "is_defined_bits");
        wf_pre_add(s, e->pp_plan_dep_bits, bw, "pp_plan_dep_bits");
        wf_pre_add(s, e->defined_bloom, sizeof(e->defined_bloom), "defined_bloom");

        const size_t nm = (size_t)e->macro_count + 1u;
        wf_pre_add(s, e->macros, nm * sizeof(WfMacro), "macros");
        wf_pre_add(s, e->mac_fast, nm * sizeof(WfMacFast), "mac_fast");
        wf_pre_add(s, e->macro_def_hash, nm * sizeof(uint64_t), "macro_def_hash");
        wf_pre_add(s, e->macro_flat_dep, nm * sizeof(uint32_t), "macro_flat_dep");
        wf_pre_add(s, e->macro_pdep, nm * sizeof(uint32_t), "macro_pdep");
        wf_pre_add(s, e->pp_tok_kind, e->pp_tok_used, "pp_tok_kind");
        wf_pre_add(s, e->pp_tok_len, e->pp_tok_used, "pp_tok_len");
        wf_pre_add(s, e->pp_tok_flags, e->pp_tok_used, "pp_tok_flags");
        wf_pre_add(s, e->pp_tok_data, (size_t)e->pp_tok_used * sizeof(uint32_t), "pp_tok_data");
        wf_pre_add(s, e->pp_param_ids, (size_t)e->pp_param_used * sizeof(uint32_t), "pp_param_ids");
        wf_pre_add(s, e->pp_hs_pool, (size_t)e->pp_hs_used * sizeof(uint32_t), "pp_hs_pool");
        wf_pre_add(s, e->pp_flat_deps, (size_t)e->pp_flat_dep_used * sizeof(uint32_t), "pp_flat_deps");
        wf_pre_add(s, e->pp_plan_deps, (size_t)e->pp_plan_dep_used * sizeof(WfPlanDep), "pp_plan_deps");
        wf_pre_add(s, e->i64_pool, (size_t)e->i64_count * sizeof(uint64_t), "i64_pool");
        wf_pre_add(s, e->i64_type, (size_t)e->i64_count * sizeof(uint32_t), "i64_type");
        wf_pre_add(s, e->i64_is_ll, (size_t)e->i64_count, "i64_is_ll");
        wf_pre_add(s, e->f64_pool, (size_t)e->f64_count * sizeof(uint64_t), "f64_pool");
        wf_pre_add(s, e->f64_is_f32, (size_t)e->f64_count, "f64_is_f32");

        wf_pre_add(s, e->structs, ((size_t)e->struct_count + 1u) * sizeof(WfStructInfo), "structs");
        wf_pre_add(s, e->lazy_structs, ((size_t)e->struct_count + 1u) * sizeof(WfLazyStruct), "lazy_structs");
        wf_pre_add(s, e->struct_fields, (size_t)e->struct_field_count * sizeof(WfStructField), "struct_fields");
        wf_pre_add(s, e->arr_info, ((size_t)e->arr_count + 1u) * sizeof(WfArrayInfo), "arr_info");
        wf_pre_add(s, e->arr_ht, 4096u * sizeof(uint16_t), "arr_ht");
        wf_pre_add(s, e->arr_ht_slots, ((size_t)e->arr_count + 1u) * sizeof(uint16_t), "arr_ht_slots");
        wf_pre_add(s, e->fn_sigs, (size_t)e->fn_sig_count * sizeof(WfFnSig), "fn_sigs");
        if (e->fn_sig_ext_types != NULL)
        {
            wf_pre_add(s, e->fn_sig_ext_types, (size_t)e->fn_sig_ext_used * sizeof(uint32_t), "fn_sig_ext_types");
        }
        wf_pre_add(s, e->vec_type_cache, (size_t)e->vec_type_count * sizeof(uint32_t), "vec_type_cache");
        wf_pre_add(s, e->lazy_protos, ((size_t)e->lazy_proto_count + 1u) * sizeof(WfLazyProto), "lazy_protos");
        wf_pre_add(s, e->lazy_tok_k, e->lazy_tok_used, "lazy_tok_k");
        wf_pre_add(s, e->lazy_tok_d, (size_t)e->lazy_tok_used * sizeof(uint32_t), "lazy_tok_d");
        if (e->inl_defs != NULL)
        {
            wf_pre_add(s, e->inl_defs, (size_t)e->inl_def_count * sizeof(WfDeferredInline), "inl_defs");
            wf_pre_add(s, e->inl_param_ids, (size_t)e->inl_param_used * sizeof(uint32_t), "inl_param_ids");
            wf_pre_add(s, e->inl_param_types, (size_t)e->inl_param_used * sizeof(uint32_t), "inl_param_types");
            wf_pre_add(s, e->inl_kind, e->inl_tok_used, "inl_kind");
            wf_pre_add(s, e->inl_len, e->inl_tok_used, "inl_len");
            wf_pre_add(s, e->inl_data, (size_t)e->inl_tok_used * sizeof(uint32_t), "inl_data");
        }
        wf_pre_add(s, e->hdr_cache, (size_t)e->hdr_cache_count * sizeof(WfHdrCacheEntry), "hdr_cache");
        for (uint32_t i = 0u; i < e->memb_dirty_count; i += 1u)
        {
            wf_pre_add(s, &e->members[e->memb_dirty_sets[i]], sizeof(WfMemberSet), "members");
        }
        wf_pre_add(s, e->memb_dirty_sets, (size_t)e->memb_dirty_count * sizeof(uint16_t), "memb_dirty_sets");
        wf_pre_add(s, e->sym_dirty_ids, (size_t)e->sym_dirty_count * sizeof(uint32_t), "sym_dirty_ids");
        wf_pre_add(s, e->tag_dirty_ids, (size_t)e->tag_dirty_count * sizeof(uint32_t), "tag_dirty_ids");

        WF_PRE_FIELD(s, e, macro_count);
        WF_PRE_FIELD(s, e, pp_tok_used);
        WF_PRE_FIELD(s, e, pp_param_used);
        WF_PRE_FIELD(s, e, pp_hs_used);
        WF_PRE_FIELD(s, e, pp_flat_dep_used);
        WF_PRE_FIELD(s, e, pp_plan_dep_used);
        WF_PRE_FIELD(s, e, i64_count);
        WF_PRE_FIELD(s, e, f64_count);
        WF_PRE_FIELD(s, e, struct_count);
        WF_PRE_FIELD(s, e, struct_field_count);
        WF_PRE_FIELD(s, e, arr_count);
        WF_PRE_FIELD(s, e, fn_sig_count);
        WF_PRE_FIELD(s, e, fn_sig_ext_used);
        WF_PRE_FIELD(s, e, vec_type_count);
        WF_PRE_FIELD(s, e, lazy_proto_count);
        WF_PRE_FIELD(s, e, lazy_tok_used);
        WF_PRE_FIELD(s, e, inl_def_count);
        WF_PRE_FIELD(s, e, inl_param_used);
        WF_PRE_FIELD(s, e, inl_tok_used);
        WF_PRE_FIELD(s, e, hdr_cache_count);
        WF_PRE_FIELD(s, e, memb_dirty_count);
        WF_PRE_FIELD(s, e, sym_dirty_count);
        WF_PRE_FIELD(s, e, tag_dirty_count);
        WF_PRE_FIELD(s, e, has_macros);
        WF_PRE_FIELD(s, e, has_defines);
        WF_PRE_FIELD(s, e, has_asm_renames);
        WF_PRE_FIELD(s, e, pp_macro_gen);
        WF_PRE_FIELD(s, e, pp_counter);
        WF_PRE_FIELD(s, e, pp_has_line_macros);
        WF_PRE_FIELD(s, e, batch_has_dyn_line_override);
        WF_PRE_FIELD(s, e, pragma_pack);
        WF_PRE_FIELD(s, e, pragma_pack_sp);
        WF_PRE_FIELD(s, e, pragma_pack_stk);
        WF_PRE_FIELD(s, e, va_list_type);
        WF_PRE_FIELD(s, e, last_ty_extra);
        WF_PRE_FIELD(s, e, cond_ran_mask);
        WF_PRE_FIELD(s, e, cond_active_cidx);
        WF_PRE_FIELD(s, e, cond_active_inc_depth);
        WF_PRE_FIELD(s, e, cond_ran_du_def_mask);
        WF_PRE_FIELD(s, e, cond_ran_du_hash);
        s->src_hwm = e->src_arena_used;
        if (e->src_arena_used > WF_PRE_SRC_BASE)
        {
            wf_pre_add(s, e->src_arena + WF_PRE_SRC_BASE, e->src_arena_used - WF_PRE_SRC_BASE, "src_arena");
        }
        if (s->overflow) why = "the snapshot overflowed";
    }
    return why;
}

static void wf_pre_restore(WfEngine* e, const WfPreSnap* s)
{
    const WfPreRange* const r = s->ranges;
    const uint32_t n = s->range_count;
    for (uint32_t i = 0u; i < n; i += 1u)
    {
        memcpy(r[i].dst, s->bytes + r[i].off, r[i].len);
    }
    e->src_arena_used = s->src_hwm;
}

static bool wf_pre_load_unit(WfEngine* e, const char* path, uint32_t pre_len, const uint8_t* pre_text, bool blank)
{
    bool ok = wf_read_source_into_slab(e, path);
    if (ok && blank)
    {
        ok = e->src_len >= pre_len && e->src_mapped_len == 0u && memcmp(e->src_arena, pre_text, pre_len) == 0;
        if (ok)
        {
            for (uint32_t i = 0u; i < pre_len; i += 1u)
            {
                if (e->src_arena[i] != '\n') e->src_arena[i] = ' ';
            }
        }
        else if (e->fail_reason == NULL)
        {
            e->fail_reason = "unit does not start with the preamble";
        }
    }
    return ok;
}

static int wf_bench_restore_cmd(int argc, char** argv)
{
    const uint32_t rounds = (uint32_t)strtoul(argv[2], NULL, 10);
    if (!wf_engine_init(&eng, BUSTER_WF_SLAB_BYTES)) return 1;
    const char* files[2048];
    uint32_t file_count = 0u;
    uint32_t reps = 20u;
    bool after_sep = false;
    for (int i = 3; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (!after_sep && strcmp(a, "--") == 0)
        {
            after_sep = true;
        }
        else if (!after_sep && strcmp(a, "--reps") == 0 && i + 1 < argc)
        {
            reps = (uint32_t)strtoul(argv[++i], NULL, 10);
        }
        else if (!after_sep && strncmp(a, "-I", 2u) == 0)
        {
            const char* dir = a[2] != '\0' ? (a + 2) : (i + 1 < argc ? argv[++i] : NULL);
            if (dir != NULL && eng.inc_dir_count < BUSTER_WF_MAX_INC_DIRS) eng.inc_dirs[eng.inc_dir_count++] = dir;
        }
        else if (!after_sep && strcmp(a, "-nostdinc") == 0)
        {
            eng.pp_nostdinc = true;
        }
        else if (after_sep && file_count < 2048u)
        {
            files[file_count++] = a;
        }
    }
    if (file_count < 2u || rounds == 0u || reps == 0u)
    {
        fprintf(stderr, "usage: --bench-restore ROUNDS [--reps N] [-I dir] -- preamble.c unit.c...\n");
        return 2;
    }
    eng.batch_mode = true;
    eng.hdr_cache_dir = NULL;
    eng.hdr_cache_enabled = false;

    // The preamble's text: the whole of the first file.
    uint8_t pre_text[4096];
    uint32_t pre_len = 0u;
    {
        FILE* const f = fopen(files[0], "rb");
        if (f == NULL) return 1;
        pre_len = (uint32_t)fread(pre_text, 1u, sizeof(pre_text), f);
        (void)fclose(f);
    }
    const uint32_t unit_count = file_count - 1u;
    const char* const* const units = files + 1u;

    // Reference: a plain batch, objects kept.
    uint8_t** const ref = calloc(unit_count, sizeof(uint8_t*));
    uint32_t* const ref_len = calloc(unit_count, sizeof(uint32_t));
    for (uint32_t u = 0u; u < unit_count; u += 1u)
    {
        if (u != 0u) wf_engine_reset_warm(&eng);
        if (!wf_read_source_into_slab(&eng, units[u]) || !wf_compile_memory(&eng, false))
        {
            fprintf(stderr, "reference compile failed on %s: %s\n", units[u], eng.fail_reason != NULL ? eng.fail_reason : "io");
            return 1;
        }
        ref[u] = malloc(eng.elf_out_size);
        memcpy(ref[u], eng.elf_out, eng.elf_out_size);
        ref_len[u] = eng.elf_out_size;
    }

    // The preamble alone, compiled with its source-arena writes placed above any unit's source.
    static WfPreSnap snap;
    snap.bytes_cap = 64u << 20;
    snap.bytes = aligned_alloc(64u, snap.bytes_cap);
    wf_engine_reset_warm(&eng);
    if (!wf_read_source_into_slab(&eng, files[0]))
    {
        return 1;
    }
    eng.src_arena_used = WF_PRE_SRC_BASE;
    if (!wf_compile_memory(&eng, false))
    {
        fprintf(stderr, "preamble compile failed: %s\n", eng.fail_reason != NULL ? eng.fail_reason : "?");
        return 1;
    }
    const char* const why = wf_pre_capture(&eng, &snap);
    if (why != NULL)
    {
        fprintf(stderr, "preamble refused: %s\n", why);
        return 1;
    }
    printf("snapshot: %u ranges, %u bytes copied a restore, nid=%u macros=%u structs=%u fields=%u fn_sigs=%u lazy_protos=%u "
           "lazy_toks=%u inl_defs=%u inl_toks=%u pp_toks=%u hdr_cache=%u memb_sets=%u src=%u\n",
           snap.range_count, snap.copy_bytes, snap.nid, eng.macro_count, eng.struct_count, eng.struct_field_count, eng.fn_sig_count,
           eng.lazy_proto_count, eng.lazy_tok_used, eng.inl_def_count, eng.inl_tok_used, eng.pp_tok_used, eng.hdr_cache_count,
           eng.memb_dirty_count, snap.src_hwm > WF_PRE_SRC_BASE ? snap.src_hwm - WF_PRE_SRC_BASE : 0u);
    {
        // The largest ranges.
        uint32_t big[8] = { 0 };
        uint32_t nb = 0u;
        for (uint32_t i = 0u; i < snap.range_count; i += 1u)
        {
            uint32_t k = nb;
            if (nb < 8u)
            {
                nb += 1u;
            }
            else if (snap.ranges[i].len > snap.ranges[big[7]].len)
            {
                k = 7u;
            }
            else
            {
                continue;
            }
            while (k > 0u && snap.ranges[big[k - 1u]].len < snap.ranges[i].len)
            {
                big[k] = big[k - 1u];
                k -= 1u;
            }
            big[k] = i;
        }
        printf("largest ranges:");
        for (uint32_t k = 0u; k < nb; k += 1u) printf(" %s=%u", snap.ranges[big[k]].what, snap.ranges[big[k]].len);
        printf("\n");
    }

    // Check: every unit over the restored state writes the reference object.
    uint32_t same = 0u;
    uint32_t differ = 0u;
    for (uint32_t u = 0u; u < unit_count; u += 1u)
    {
        wf_engine_reset_warm(&eng);
        const bool loaded = wf_pre_load_unit(&eng, units[u], pre_len, pre_text, true);
        if (!loaded || eng.src_arena_used > WF_PRE_SRC_BASE || eng.batch_ident_epoch != snap.epoch)
        {
            fprintf(stderr, "restore load failed on %s: %s\n", units[u], eng.fail_reason != NULL ? eng.fail_reason : "arena or epoch");
            return 1;
        }
        wf_pre_restore(&eng, &snap);
        if (!wf_compile_memory(&eng, false))
        {
            fprintf(stderr, "restored compile failed on %s: %s\n", units[u], eng.fail_reason != NULL ? eng.fail_reason : "?");
            differ += 1u;
            continue;
        }
        if (eng.elf_out_size == ref_len[u] && memcmp(eng.elf_out, ref[u], ref_len[u]) == 0)
        {
            same += 1u;
        }
        else
        {
            differ += 1u;
            if (differ <= 4u) fprintf(stderr, "object differs: %s (%u vs %u bytes)\n", units[u], eng.elf_out_size, ref_len[u]);
        }
    }
    printf("check: %u of %u units write the reference object over the restore (%u differ)\n", same, unit_count, differ);

    // Kernel timings.
    uint64_t t0 = wf_now_ns();
    for (uint32_t r = 0u; r < rounds; r += 1u)
    {
        wf_engine_reset_warm(&eng);
        wf_pre_restore(&eng, &snap);
    }
    uint64_t t1 = wf_now_ns();
    const double ns_reset_restore = (double)(t1 - t0) / (double)rounds;
    wf_engine_reset_warm(&eng);
    t0 = wf_now_ns();
    for (uint32_t r = 0u; r < rounds; r += 1u)
    {
        wf_engine_reset_warm(&eng);
    }
    t1 = wf_now_ns();
    const double ns_reset = (double)(t1 - t0) / (double)rounds;
    t0 = wf_now_ns();
    for (uint32_t r = 0u; r < rounds; r += 1u)
    {
        wf_pre_restore(&eng, &snap);
    }
    t1 = wf_now_ns();
    const double ns_restore = (double)(t1 - t0) / (double)rounds;
    printf("kernel (%u rounds): reset+restore %.3f us, reset alone %.3f us, restore alone %.3f us\n", rounds, ns_reset_restore / 1e3,
           ns_reset / 1e3, ns_restore / 1e3);

    // Batches end to end, in process: plain against restored, interleaved, best of reps.
    uint64_t best_plain = UINT64_MAX;
    uint64_t best_restored = UINT64_MAX;
    uint64_t sum_plain = 0u;
    uint64_t sum_restored = 0u;
    for (uint32_t k = 0u; k < reps; k += 1u)
    {
        for (uint32_t arm = 0u; arm < 2u; arm += 1u)
        {
            const bool restored = ((k + arm) & 1u) != 0u;
            const uint64_t b0 = wf_now_ns();
            for (uint32_t u = 0u; u < unit_count; u += 1u)
            {
                wf_engine_reset_warm(&eng);
                const bool loaded = wf_pre_load_unit(&eng, units[u], pre_len, pre_text, restored);
                if (restored && loaded) wf_pre_restore(&eng, &snap);
                if (!loaded || !wf_compile_memory(&eng, false))
                {
                    fprintf(stderr, "timed compile failed on %s\n", units[u]);
                    return 1;
                }
            }
            const uint64_t b1 = wf_now_ns() - b0;
            if (restored)
            {
                sum_restored += b1;
                if (b1 < best_restored) best_restored = b1;
            }
            else
            {
                sum_plain += b1;
                if (b1 < best_plain) best_plain = b1;
            }
        }
    }
    printf("batch of %u units (%u reps each, interleaved): plain best %.3f ms mean %.3f ms; restored best %.3f ms mean %.3f ms\n",
           unit_count, reps, (double)best_plain / 1e6, (double)sum_plain / (double)reps / 1e6, (double)best_restored / 1e6,
           (double)sum_restored / (double)reps / 1e6);
    fflush(stdout);
    _exit(differ == 0u ? 0 : 3);
}

int main(int argc, char** argv)
{
    if (argc >= 2 && strcmp(argv[1], "--perf-stages") == 0)
    {
        return wf_run_perf_stages_cmd(argc, argv);
    }

    if (argc >= 4 && strcmp(argv[1], "--bench-restore") == 0)
    {
        return wf_bench_restore_cmd(argc, argv);
    }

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
            else if (strcmp(a, "--tile-target") == 0 && i + 1 < argc)
            {
                eng.tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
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
                if (strcmp(a, "--tile-target") == 0 && i + 1 < argc)
                {
                    eng.tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
                    continue;
                }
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
    bool do_census = false;
    bool no_write = false;
    const char* census_json_path = NULL;
    const char* record_path = NULL;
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
        else if (strcmp(a, "--tile-target") == 0 && i + 1 < argc)
        {
            eng.tile_target = (uint32_t)strtoul(argv[++i], NULL, 10);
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
        else if (strcmp(a, "--record") == 0 && i + 1 < argc)
        {
            record_path = argv[++i];
        }
        else if (strcmp(a, "--no-write") == 0)
        {
            no_write = true;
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
        fprintf(stderr, "usage: buster-wf [-nostdinc] [-I dir] [-D NAME[=VAL]] [-U NAME] [--tile-target N] [--census] [--census-json out.json] [--record out.wfr] [--no-write] -c input.c [-o output.o]\n");
        return 1;
    }
    eng.batch_mode = in_count > 1u;
    if (do_census)
    {
        memset(&g_census, 0, sizeof(g_census));
        eng.census = &g_census;
    }
    if (record_path != NULL)
    {
        memset(&g_rec, 0, sizeof(g_rec));
        eng.rec = &g_rec;
    }

    char obuf[1024];
    for (uint32_t fi = 0u; fi < in_count; fi += 1u)
    {
        if (fi != 0u) wf_engine_reset_warm(&eng);
        const char* dst_o = out_path;
        if (dst_o == NULL && !no_write)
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
            (!no_write && !wf_write_elf_file(&eng, dst_o)))
        {
            fprintf(stderr, "fatal error: wavefront compile failed (%s): %s\n", in_files[fi],
                    eng.fail_reason != NULL ? eng.fail_reason : "memory/io");
            wf_rec_destroy_cold(&g_rec);
            return 1;
        }
    }
    if (do_census)
    {
        wf_print_census_report(&g_census);
        if (census_json_path != NULL && !wf_write_census_json(&g_census, census_json_path))
        {
            fprintf(stderr, "fatal error: failed to write census json %s\n", census_json_path);
            wf_rec_destroy_cold(&g_rec);
            return 1;
        }
    }
    if (record_path != NULL)
    {
        if (!wf_rec_write_file_cold(&g_rec, record_path))
        {
            fprintf(stderr, "fatal error: failed to write recording %s\n", record_path);
            wf_rec_destroy_cold(&g_rec);
            return 1;
        }
        printf("recorded %s: units=%u funcs=%u toks=%u events=%u syms=%u structs=%u fields=%u\n",
               record_path, g_rec.cur_unit, g_rec.func_count, g_rec.tok_count,
               g_rec.ev_count, g_rec.sym_count, g_rec.struct_count, g_rec.field_count);
        wf_rec_destroy_cold(&g_rec);
    }
    fflush(stdout);
    _exit(0);
}
