// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Generates src/buster/compiler/target_x86.h by probing clang and llc directly for every x86-64
// __attribute__((target(...))) feature and CPU name and its exact AVX / AVX-512F return-ABI effect (#6793).
//
// Usage:
//   clang -O2 -Wall -Wextra -Werror src/buster/tools/dev/target_tables.c -o build/target_tables
//   ./build/target_tables [--clang PATH] [--llc PATH] [--objdump PATH] [--out PATH]

#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum
{
    TGT_MAX_NAMES = 4096,
    TGT_MAX_LEN = 64,
    TGT_AVX_ON = 1,
    TGT_AVX512F_ON = 2,
    TGT_AVX_OFF = 4,
    TGT_AVX512F_OFF = 8,
};

typedef struct TgtName TgtName;
struct TgtName
{
    char text[TGT_MAX_LEN];
};

typedef struct TgtList TgtList;
struct TgtList
{
    TgtName items[TGT_MAX_NAMES];
    size_t count;
};

typedef struct TgtProbe TgtProbe;
struct TgtProbe
{
    bool valid;
    bool ymm;
    bool zmm;
};

typedef struct TgtRow TgtRow;
struct TgtRow
{
    char name[TGT_MAX_LEN];
    uint8_t bits;
};

static bool tgt_list_has(const TgtList* list, const char* s)
{
    bool found = false;
    for (size_t i = 0u; i < list->count && !found; i += 1u)
    {
        found = strcmp(list->items[i].text, s) == 0;
    }
    return found;
}

static bool tgt_list_add(TgtList* list, const char* s)
{
    bool ok = true;
    const size_t len = strlen(s);
    if (len > 0u && len < TGT_MAX_LEN && !tgt_list_has(list, s))
    {
        if (list->count >= TGT_MAX_NAMES)
        {
            ok = false;
        }
        else
        {
            memcpy(list->items[list->count].text, s, len + 1u);
            list->count += 1u;
        }
    }
    return ok;
}

static bool tgt_first_line(const char* cmd, char* out, size_t cap)
{
    bool ok = false;
    FILE* const fp = popen(cmd, "r");
    if (fp != NULL)
    {
        if (fgets(out, (int)cap, fp) != NULL)
        {
            size_t len = strlen(out);
            while (len > 0u && (out[len - 1u] == '\n' || out[len - 1u] == '\r'))
            {
                out[--len] = '\0';
            }
            ok = true;
        }
        (void)pclose(fp);
    }
    return ok;
}

static bool tgt_collect_llc_features(const char* llc, TgtList* out)
{
    bool ok = false;
    char cmd[1024];
    snprintf(cmd, sizeof(cmd), "'%s' -march=x86-64 -mattr=help 2>&1", llc);
    FILE* const fp = popen(cmd, "r");
    if (fp != NULL)
    {
        ok = true;
        char line[512];
        bool in_attrs = false;
        while (fgets(line, (int)sizeof(line), fp) != NULL && ok)
        {
            if (strstr(line, "Available features for this target:") != NULL)
            {
                in_attrs = true;
            }
            else if (in_attrs && line[0] == ' ' && line[1] == ' ' &&
                     (islower((unsigned char)line[2]) || isdigit((unsigned char)line[2])))
            {
                size_t len = 0u;
                while (line[2u + len] != '\0' && !isspace((unsigned char)line[2u + len]))
                {
                    len += 1u;
                }
                if (len > 0u && len < TGT_MAX_LEN)
                {
                    char tok[TGT_MAX_LEN];
                    memcpy(tok, line + 2u, len);
                    tok[len] = '\0';
                    ok = tgt_list_add(out, tok);
                }
            }
        }
        (void)pclose(fp);
    }
    return ok && out->count > 0u;
}

static bool tgt_collect_clang_cpus(const char* clang, TgtList* out)
{
    bool ok = false;
    char cmd[1024];
    snprintf(cmd, sizeof(cmd), "'%s' --print-supported-cpus --target=x86_64-linux-gnu 2>&1", clang);
    FILE* const fp = popen(cmd, "r");
    if (fp != NULL)
    {
        ok = true;
        char line[512];
        while (fgets(line, (int)sizeof(line), fp) != NULL && ok)
        {
            if (line[0] == '\t')
            {
                char* s = line + 1;
                size_t len = strlen(s);
                while (len > 0u && isspace((unsigned char)s[len - 1u]))
                {
                    s[--len] = '\0';
                }
                if (len > 0u)
                {
                    ok = tgt_list_add(out, s);
                }
            }
        }
        (void)pclose(fp);
    }
    return ok && out->count > 0u;
}

static bool tgt_probe_batch(const char* clang, const char* objdump, const char* tmpdir, const char* march,
                            const char* prefix, const TgtList* items, TgtProbe* out)
{
    bool ok = false;
    char cpath[512];
    char opath[512];
    char lpath[512];
    snprintf(cpath, sizeof(cpath), "%s/probe.c", tmpdir);
    snprintf(opath, sizeof(opath), "%s/probe.o", tmpdir);
    snprintf(lpath, sizeof(lpath), "%s/probe.err", tmpdir);

    FILE* const cf = fopen(cpath, "wb");
    if (cf != NULL)
    {
        fputs("typedef int V8 __attribute__((vector_size(32)));\n", cf);
        fputs("typedef int V16 __attribute__((vector_size(64)));\n", cf);
        fputs("V8 g8;\nV16 g16;\n", cf);
        for (size_t i = 0u; i < items->count; i += 1u)
        {
            fprintf(cf, "__attribute__((target(\"%s%s\"))) V8 f%zu_8(void) { return g8; }\n", prefix, items->items[i].text, i);
            fprintf(cf, "__attribute__((target(\"%s%s\"))) V16 f%zu_16(void) { return g16; }\n", prefix, items->items[i].text, i);
            out[i] = (TgtProbe){ .valid = true, .ymm = false, .zmm = false };
        }
        fclose(cf);

        char cmd[2048];
        snprintf(cmd, sizeof(cmd), "'%s' -O1 -march=%s -Wno-psabi -c '%s' -o '%s' 2>'%s'", clang, march, cpath, opath, lpath);
        if (system(cmd) == 0)
        {
            FILE* const ef = fopen(lpath, "rb");
            if (ef != NULL)
            {
                char line[1024];
                while (fgets(line, (int)sizeof(line), ef) != NULL)
                {
                    if (strstr(line, "attribute ignored") != NULL)
                    {
                        const char* const p = strstr(line, "probe.c:");
                        if (p != NULL)
                        {
                            const unsigned long ln = strtoul(p + 8, NULL, 10);
                            if (ln >= 5ul)
                            {
                                const size_t idx = (size_t)((ln - 5ul) / 2ul);
                                if (idx < items->count)
                                {
                                    out[idx].valid = false;
                                }
                            }
                        }
                    }
                }
                fclose(ef);
            }

            snprintf(cmd, sizeof(cmd), "'%s' -d --no-show-raw-insn '%s'", objdump, opath);
            FILE* const df = popen(cmd, "r");
            if (df != NULL)
            {
                char line[512];
                size_t cur_idx = items->count;
                bool cur_is_16 = false;
                while (fgets(line, (int)sizeof(line), df) != NULL)
                {
                    const char* const lt = strstr(line, " <f");
                    if (lt != NULL && strstr(lt, ">:") != NULL)
                    {
                        char* end = NULL;
                        const unsigned long idx = strtoul(lt + 3, &end, 10);
                        cur_idx = items->count;
                        if (end != NULL && end[0] == '_' && idx < items->count)
                        {
                            cur_idx = (size_t)idx;
                            cur_is_16 = end[1] == '1';
                        }
                    }
                    else if (cur_idx < items->count)
                    {
                        if (!cur_is_16 && strstr(line, "%ymm0") != NULL)
                        {
                            out[cur_idx].ymm = true;
                        }
                        if (cur_is_16 && strstr(line, "%zmm0") != NULL)
                        {
                            out[cur_idx].zmm = true;
                        }
                    }
                }
                ok = pclose(df) == 0;
            }
        }
    }
    return ok;
}

static int tgt_row_cmp(const void* a, const void* b)
{
    const TgtRow* const ra = (const TgtRow*)a;
    const TgtRow* const rb = (const TgtRow*)b;
    return strcmp(ra->name, rb->name);
}

static const char* tgt_bits_expr(uint8_t bits)
{
    const char* expr = "0u";
    if (bits == (uint8_t)TGT_AVX_ON)
    {
        expr = "BUSTER_WF_TGT_AVX_ON";
    }
    else if (bits == (uint8_t)(TGT_AVX_ON | TGT_AVX512F_ON))
    {
        expr = "BUSTER_WF_TGT_AVX_ON | BUSTER_WF_TGT_AVX512F_ON";
    }
    else if (bits == (uint8_t)(TGT_AVX_ON | TGT_AVX512F_OFF))
    {
        expr = "BUSTER_WF_TGT_AVX_ON | BUSTER_WF_TGT_AVX512F_OFF";
    }
    else if (bits == (uint8_t)TGT_AVX512F_OFF)
    {
        expr = "BUSTER_WF_TGT_AVX512F_OFF";
    }
    else if (bits == (uint8_t)(TGT_AVX_OFF | TGT_AVX512F_OFF))
    {
        expr = "BUSTER_WF_TGT_AVX_OFF | BUSTER_WF_TGT_AVX512F_OFF";
    }
    return expr;
}

static void tgt_write_table(FILE* out, const char* decl, const TgtRow* rows, size_t count)
{
    fprintf(out, "static const WfTargetEntry %s[%zu] = {\n", decl, count);
    for (size_t i = 0u; i < count; i += 1u)
    {
        fprintf(out, "    { \"%s\", %zuu, %s },\n", rows[i].name, strlen(rows[i].name), tgt_bits_expr(rows[i].bits));
    }
    fputs("};\n", out);
}

int main(int argc, char** argv)
{
    const char* clang = "clang";
    const char* llc = "llc";
    const char* objdump = "objdump";
    const char* out_path = NULL;
    bool args_ok = true;
    for (int i = 1; i < argc && args_ok; i += 1)
    {
        if (strcmp(argv[i], "--clang") == 0 && i + 1 < argc)
        {
            clang = argv[++i];
        }
        else if (strcmp(argv[i], "--llc") == 0 && i + 1 < argc)
        {
            llc = argv[++i];
        }
        else if (strcmp(argv[i], "--objdump") == 0 && i + 1 < argc)
        {
            objdump = argv[++i];
        }
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
        {
            out_path = argv[++i];
        }
        else
        {
            fprintf(stderr, "usage: %s [--clang PATH] [--llc PATH] [--objdump PATH] [--out PATH]\n", argv[0]);
            args_ok = false;
        }
    }

    int status = 1;
    TgtList raw_feats = { 0 };
    TgtList cand_feats = { 0 };
    TgtList cand_cpus = { 0 };
    char tmpdir[128] = "/tmp/wf_target_tables_XXXXXX";
    bool made_tmp = false;

    if (args_ok && tgt_collect_llc_features(llc, &raw_feats) && tgt_collect_clang_cpus(clang, &cand_cpus))
    {
        bool ok = true;
        for (size_t i = 0u; i < raw_feats.count && ok; i += 1u)
        {
            char neg[TGT_MAX_LEN];
            ok = tgt_list_add(&cand_feats, raw_feats.items[i].text);
            if (ok && snprintf(neg, sizeof(neg), "no-%s", raw_feats.items[i].text) < (int)sizeof(neg))
            {
                ok = tgt_list_add(&cand_feats, neg);
            }
        }
        static const char* const extras[] = {
            "general-regs-only",
            "no-general-regs-only",
            "apxf",
            "no-apxf",
        };
        for (size_t i = 0u; i < sizeof(extras) / sizeof(extras[0]) && ok; i += 1u)
        {
            ok = tgt_list_add(&cand_feats, extras[i]);
        }
        made_tmp = ok && mkdtemp(tmpdir) != NULL;
        if (made_tmp)
        {
            TgtProbe* const f0 = (TgtProbe*)calloc(cand_feats.count, sizeof(TgtProbe));
            TgtProbe* const f3 = (TgtProbe*)calloc(cand_feats.count, sizeof(TgtProbe));
            TgtProbe* const f4 = (TgtProbe*)calloc(cand_feats.count, sizeof(TgtProbe));
            TgtProbe* const c0 = (TgtProbe*)calloc(cand_cpus.count, sizeof(TgtProbe));
            TgtProbe* const c4 = (TgtProbe*)calloc(cand_cpus.count, sizeof(TgtProbe));
            TgtRow* const frows = (TgtRow*)calloc(cand_feats.count, sizeof(TgtRow));
            TgtRow* const crows = (TgtRow*)calloc(cand_cpus.count, sizeof(TgtRow));
            if (f0 != NULL && f3 != NULL && f4 != NULL && c0 != NULL && c4 != NULL && frows != NULL && crows != NULL &&
                tgt_probe_batch(clang, objdump, tmpdir, "x86-64", "", &cand_feats, f0) &&
                tgt_probe_batch(clang, objdump, tmpdir, "x86-64-v3", "", &cand_feats, f3) &&
                tgt_probe_batch(clang, objdump, tmpdir, "x86-64-v4", "", &cand_feats, f4) &&
                tgt_probe_batch(clang, objdump, tmpdir, "x86-64", "arch=", &cand_cpus, c0) &&
                tgt_probe_batch(clang, objdump, tmpdir, "x86-64-v4", "arch=", &cand_cpus, c4))
            {
                size_t nf = 0u;
                size_t nc = 0u;
                bool consistent = true;
                for (size_t i = 0u; i < cand_feats.count && consistent; i += 1u)
                {
                    if (f0[i].valid != f3[i].valid || f0[i].valid != f4[i].valid)
                    {
                        fprintf(stderr, "inconsistent feature validity for %s\n", cand_feats.items[i].text);
                        consistent = false;
                    }
                    else if (f0[i].valid)
                    {
                        uint8_t bits = 0u;
                        if (f0[i].ymm && f3[i].ymm && f4[i].ymm)
                        {
                            bits |= TGT_AVX_ON;
                        }
                        else if (!f0[i].ymm && !f3[i].ymm && !f4[i].ymm)
                        {
                            bits |= TGT_AVX_OFF;
                        }
                        else if (!(!f0[i].ymm && f3[i].ymm && f4[i].ymm))
                        {
                            fprintf(stderr, "unexpected avx transition for %s\n", cand_feats.items[i].text);
                            consistent = false;
                        }
                        if (f0[i].zmm && f3[i].zmm && f4[i].zmm)
                        {
                            bits |= TGT_AVX512F_ON;
                        }
                        else if (!f0[i].zmm && !f3[i].zmm && !f4[i].zmm)
                        {
                            bits |= TGT_AVX512F_OFF;
                        }
                        else if (!(!f0[i].zmm && !f3[i].zmm && f4[i].zmm))
                        {
                            fprintf(stderr, "unexpected avx512f transition for %s\n", cand_feats.items[i].text);
                            consistent = false;
                        }
                        memcpy(frows[nf].name, cand_feats.items[i].text, TGT_MAX_LEN);
                        frows[nf].bits = bits;
                        nf += 1u;
                    }
                }
                for (size_t i = 0u; i < cand_cpus.count && consistent; i += 1u)
                {
                    if (c0[i].valid != c4[i].valid)
                    {
                        fprintf(stderr, "inconsistent CPU validity for %s\n", cand_cpus.items[i].text);
                        consistent = false;
                    }
                    else if (c0[i].valid)
                    {
                        if (c0[i].ymm != c4[i].ymm || c0[i].zmm != c4[i].zmm)
                        {
                            fprintf(stderr, "CPU %s depends on -march\n", cand_cpus.items[i].text);
                            consistent = false;
                        }
                        else
                        {
                            const uint8_t bits = c0[i].zmm   ? (uint8_t)(TGT_AVX_ON | TGT_AVX512F_ON)
                                                 : c0[i].ymm ? (uint8_t)(TGT_AVX_ON | TGT_AVX512F_OFF)
                                                             : (uint8_t)(TGT_AVX_OFF | TGT_AVX512F_OFF);
                            memcpy(crows[nc].name, cand_cpus.items[i].text, TGT_MAX_LEN);
                            crows[nc].bits = bits;
                            nc += 1u;
                        }
                    }
                }

                if (consistent)
                {
                    qsort(frows, nf, sizeof(TgtRow), tgt_row_cmp);
                    qsort(crows, nc, sizeof(TgtRow), tgt_row_cmp);

                    char clang_ver[256] = "unknown";
                    char llc_ver[256] = "unknown";
                    char vcmd[512];
                    snprintf(vcmd, sizeof(vcmd), "'%s' --version 2>&1", clang);
                    (void)tgt_first_line(vcmd, clang_ver, sizeof(clang_ver));
                    snprintf(vcmd, sizeof(vcmd), "'%s' --version 2>&1 | sed -n '2p'", llc);
                    (void)tgt_first_line(vcmd, llc_ver, sizeof(llc_ver));

                    FILE* const out = out_path != NULL ? fopen(out_path, "wb") : stdout;
                    if (out != NULL)
                    {
                        fputs("// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception\n", out);
                        fputs("// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.\n", out);
                        fputs("// Auto-generated by src/buster/tools/dev/target_tables.c; do not hand-edit (#6793).\n", out);
                        fprintf(out, "// Generator inputs: %s | %s\n", clang_ver, llc_ver);
                        fprintf(out, "// Probed %zu candidate features -> %zu accepted; %zu candidate CPUs -> %zu accepted.\n",
                                cand_feats.count, nf, cand_cpus.count, nc);
                        fputs("#pragma once\n\n", out);
                        fputs("typedef struct WfTargetEntry WfTargetEntry;\n", out);
                        fputs("struct WfTargetEntry\n{\n", out);
                        fputs("    const char* name;\n", out);
                        fputs("    uint8_t len;\n", out);
                        fputs("    uint8_t bits;\n", out);
                        fputs("};\n\n", out);
                        tgt_write_table(out, "wf_target_features", frows, nf);
                        fputc('\n', out);
                        tgt_write_table(out, "wf_target_cpus", crows, nc);
                        if (out_path != NULL)
                        {
                            fclose(out);
                        }
                        status = 0;
                    }
                }
            }
            free(f0);
            free(f3);
            free(f4);
            free(c0);
            free(c4);
            free(frows);
            free(crows);
        }
    }

    if (made_tmp)
    {
        char rm_cmd[256];
        snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s'", tmpdir);
        (void)system(rm_cmd);
    }
    return status;
}
