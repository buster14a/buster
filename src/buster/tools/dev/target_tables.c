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

typedef struct TgtMask TgtMask;
struct TgtMask
{
    uint64_t lo;
    uint64_t hi;
};

typedef struct TgtRow TgtRow;
struct TgtRow
{
    char name[TGT_MAX_LEN];
    uint8_t bits;
    uint8_t feat_bit;
    TgtMask on;
    TgtMask off;
};

typedef struct TgtPostRule TgtPostRule;
struct TgtPostRule
{
    uint8_t trigger_bit;
    TgtMask add;
};

static TgtMask tgt_mask_bit(uint32_t bit)
{
    TgtMask m = { 0u, 0u };
    if (bit < 64u)
    {
        m.lo = UINT64_C(1) << bit;
    }
    else if (bit < 128u)
    {
        m.hi = UINT64_C(1) << (bit - 64u);
    }
    return m;
}

static bool tgt_mask_has(TgtMask m, uint32_t bit)
{
    return bit < 64u ? ((m.lo >> bit) & 1u) != 0u : (bit < 128u && ((m.hi >> (bit - 64u)) & 1u) != 0u);
}

static TgtMask tgt_mask_or(TgtMask a, TgtMask b)
{
    return (TgtMask){ a.lo | b.lo, a.hi | b.hi };
}

static TgtMask tgt_mask_andnot(TgtMask a, TgtMask b)
{
    return (TgtMask){ a.lo & ~b.lo, a.hi & ~b.hi };
}

static bool tgt_mask_any(TgtMask m)
{
    return (m.lo | m.hi) != 0u;
}

static bool tgt_mask_eq(TgtMask a, TgtMask b)
{
    return a.lo == b.lo && a.hi == b.hi;
}

static uint8_t tgt_find_feat_bit(const TgtRow* frows, size_t nf, const char* name, size_t len)
{
    uint8_t bit = 255u;
    for (size_t i = 0u; i < nf && bit == 255u; i += 1u)
    {
        if (frows[i].feat_bit != 255u && strlen(frows[i].name) == len && memcmp(frows[i].name, name, len) == 0)
        {
            bit = frows[i].feat_bit;
        }
    }
    return bit;
}

static void tgt_parse_ir_features(const char* str, const TgtRow* frows, size_t nf, TgtMask* out_plus, TgtMask* out_minus)
{
    TgtMask plus = { 0u, 0u };
    TgtMask minus = { 0u, 0u };
    const char* p = str;
    while (*p != '\0')
    {
        const char sign = *p;
        if (sign == '+' || sign == '-')
        {
            p += 1;
            const char* const s = p;
            while (*p != '\0' && *p != ',')
            {
                p += 1;
            }
            const uint8_t bit = tgt_find_feat_bit(frows, nf, s, (size_t)(p - s));
            if (bit != 255u)
            {
                const TgtMask bm = tgt_mask_bit(bit);
                if (sign == '+')
                {
                    plus = tgt_mask_or(plus, bm);
                }
                else
                {
                    minus = tgt_mask_or(minus, bm);
                }
            }
        }
        else
        {
            while (*p != '\0' && *p != ',')
            {
                p += 1;
            }
        }
        if (*p == ',')
        {
            p += 1;
        }
    }
    *out_plus = plus;
    *out_minus = minus;
}

static bool tgt_probe_llvm_ir(const char* clang, const char* tmpdir, TgtRow* frows, size_t nf, TgtRow* crows, size_t nc,
                              TgtMask* out_base, TgtPostRule* post_rules, size_t* out_post_count, uint8_t* bit_to_feat,
                              size_t* out_bit_count)
{
    bool ok = false;
    size_t nbits = 0u;
    for (size_t i = 0u; i < nf; i += 1u)
    {
        frows[i].feat_bit = 255u;
        frows[i].on = (TgtMask){ 0u, 0u };
        frows[i].off = (TgtMask){ 0u, 0u };
        if (strncmp(frows[i].name, "no-", 3u) != 0 && strcmp(frows[i].name, "general-regs-only") != 0 &&
            strcmp(frows[i].name, "apxf") != 0 && nbits < 128u)
        {
            frows[i].feat_bit = (uint8_t)nbits;
            bit_to_feat[nbits] = (uint8_t)i;
            nbits += 1u;
        }
    }
    for (size_t i = 0u; i < nc; i += 1u)
    {
        crows[i].feat_bit = 255u;
        crows[i].on = (TgtMask){ 0u, 0u };
        crows[i].off = (TgtMask){ 0u, 0u };
    }
    *out_bit_count = nbits;

    char cpath[512];
    char lpath[512];
    snprintf(cpath, sizeof(cpath), "%s/ir_probe.c", tmpdir);
    snprintf(lpath, sizeof(lpath), "%s/ir_probe.ll", tmpdir);
    FILE* const cf = fopen(cpath, "wb");
    if (cf != NULL && nbits <= 128u)
    {
        fputs("void f_base(void) {}\n", cf);
        for (size_t i = 0u; i < nf; i += 1u)
        {
            fprintf(cf, "__attribute__((target(\"%s\"))) void ff_%zu(void) {}\n", frows[i].name, i);
            if (strncmp(frows[i].name, "no-", 3u) != 0 && strcmp(frows[i].name, "general-regs-only") != 0)
            {
                fprintf(cf, "__attribute__((target(\"general-regs-only,no-fxsr,%s\"))) void fp_%zu(void) {}\n", frows[i].name, i);
                if (frows[i].feat_bit != 255u)
                {
                    fprintf(cf, "__attribute__((target(\"%s,no-%s\"))) void fn_%zu(void) {}\n", frows[i].name, frows[i].name, i);
                }
            }
        }
        for (size_t i = 0u; i < nc; i += 1u)
        {
            fprintf(cf, "__attribute__((target(\"arch=%s\"))) void fc_%zu(void) {}\n", crows[i].name, i);
        }
        fclose(cf);

        char cmd[2048];
        snprintf(cmd, sizeof(cmd), "'%s' -O0 -march=x86-64 -S -emit-llvm '%s' -o '%s' 2>/dev/null", clang, cpath, lpath);
        if (system(cmd) == 0)
        {
            enum
            {
                MAX_ATTR_GROUPS = 2048
            };
            TgtMask* const ag_plus = (TgtMask*)calloc(MAX_ATTR_GROUPS, sizeof(TgtMask));
            TgtMask* const ag_minus = (TgtMask*)calloc(MAX_ATTR_GROUPS, sizeof(TgtMask));
            uint32_t* const ff_ag = (uint32_t*)calloc(nf, sizeof(uint32_t));
            uint32_t* const fp_ag = (uint32_t*)calloc(nf, sizeof(uint32_t));
            uint32_t* const fn_ag = (uint32_t*)calloc(nf, sizeof(uint32_t));
            uint32_t* const fc_ag = (uint32_t*)calloc(nc, sizeof(uint32_t));
            uint32_t base_ag = UINT32_MAX;
            FILE* const lf = fopen(lpath, "rb");
            if (lf != NULL && ag_plus != NULL && ag_minus != NULL && ff_ag != NULL && fp_ag != NULL && fn_ag != NULL && fc_ag != NULL)
            {
                for (size_t i = 0u; i < nf; i += 1u)
                {
                    ff_ag[i] = UINT32_MAX;
                    fp_ag[i] = UINT32_MAX;
                    fn_ag[i] = UINT32_MAX;
                }
                for (size_t i = 0u; i < nc; i += 1u)
                {
                    fc_ag[i] = UINT32_MAX;
                }
                char line[16384];
                while (fgets(line, (int)sizeof(line), lf) != NULL)
                {
                    if (strncmp(line, "define ", 7u) == 0)
                    {
                        const char* const at = strchr(line, '@');
                        const char* const hash = at != NULL ? strstr(at, ") #") : NULL;
                        if (at != NULL && hash != NULL)
                        {
                            const unsigned long ag = strtoul(hash + 3, NULL, 10);
                            if (ag < MAX_ATTR_GROUPS)
                            {
                                if (strncmp(at + 1, "f_base(", 7u) == 0)
                                {
                                    base_ag = (uint32_t)ag;
                                }
                                else if (strncmp(at + 1, "ff_", 3u) == 0)
                                {
                                    const unsigned long idx = strtoul(at + 4, NULL, 10);
                                    if (idx < nf)
                                    {
                                        ff_ag[idx] = (uint32_t)ag;
                                    }
                                }
                                else if (strncmp(at + 1, "fp_", 3u) == 0)
                                {
                                    const unsigned long idx = strtoul(at + 4, NULL, 10);
                                    if (idx < nf)
                                    {
                                        fp_ag[idx] = (uint32_t)ag;
                                    }
                                }
                                else if (strncmp(at + 1, "fn_", 3u) == 0)
                                {
                                    const unsigned long idx = strtoul(at + 4, NULL, 10);
                                    if (idx < nf)
                                    {
                                        fn_ag[idx] = (uint32_t)ag;
                                    }
                                }
                                else if (strncmp(at + 1, "fc_", 3u) == 0)
                                {
                                    const unsigned long idx = strtoul(at + 4, NULL, 10);
                                    if (idx < nc)
                                    {
                                        fc_ag[idx] = (uint32_t)ag;
                                    }
                                }
                            }
                        }
                    }
                    else if (strncmp(line, "attributes #", 12u) == 0)
                    {
                        const unsigned long ag = strtoul(line + 12, NULL, 10);
                        const char* const tf = strstr(line, "\"target-features\"=\"");
                        if (ag < MAX_ATTR_GROUPS && tf != NULL)
                        {
                            const char* const val = tf + 19;
                            char* const end = strchr(val, '"');
                            if (end != NULL)
                            {
                                *end = '\0';
                                tgt_parse_ir_features(val, frows, nf, &ag_plus[ag], &ag_minus[ag]);
                            }
                        }
                    }
                }
                fclose(lf);

                ok = base_ag != UINT32_MAX;
                if (ok)
                {
                    *out_base = ag_plus[base_ag];
                    size_t npost = 0u;
                    for (size_t i = 0u; i < nf && ok; i += 1u)
                    {
                        ok = ff_ag[i] != UINT32_MAX;
                        if (ok && frows[i].feat_bit != 255u)
                        {
                            ok = fp_ag[i] != UINT32_MAX && fn_ag[i] != UINT32_MAX;
                            if (ok)
                            {
                                const TgtMask p = tgt_mask_andnot(ag_plus[ff_ag[i]], *out_base);
                                const TgtMask pn = tgt_mask_andnot(ag_plus[fn_ag[i]], *out_base);
                                const TgtMask gone = tgt_mask_andnot(tgt_mask_andnot(p, pn), tgt_mask_bit(frows[i].feat_bit));
                                if (tgt_mask_any(gone))
                                {
                                    if (npost < 16u)
                                    {
                                        post_rules[npost++] = (TgtPostRule){
                                            .trigger_bit = frows[i].feat_bit,
                                            .add = gone,
                                        };
                                    }
                                    else
                                    {
                                        ok = false;
                                    }
                                }
                            }
                        }
                    }
                    *out_post_count = npost;

                    for (size_t i = 0u; i < nf && ok; i += 1u)
                    {
                        frows[i].off = ag_minus[ff_ag[i]];
                        if (fp_ag[i] != UINT32_MAX)
                        {
                            const TgtMask full = ag_plus[fp_ag[i]];
                            TgtMask on = full;
                            for (size_t r = 0u; r < npost; r += 1u)
                            {
                                if (tgt_mask_has(full, post_rules[r].trigger_bit))
                                {
                                    on = tgt_mask_andnot(on, post_rules[r].add);
                                }
                            }
                            if (frows[i].feat_bit != 255u)
                            {
                                on = tgt_mask_or(on, tgt_mask_bit(frows[i].feat_bit));
                            }
                            frows[i].on = on;
                            // Self-verify: applying post_rules to frows[i].on reproduces full bit-for-bit.
                            TgtMask check = on;
                            for (size_t r = 0u; r < npost; r += 1u)
                            {
                                if (tgt_mask_has(check, post_rules[r].trigger_bit))
                                {
                                    check = tgt_mask_or(check, post_rules[r].add);
                                }
                            }
                            if (!tgt_mask_eq(check, full))
                            {
                                fprintf(stderr, "post-rule self-check failed for %s\n", frows[i].name);
                                ok = false;
                            }
                        }
                    }
                    for (size_t i = 0u; i < nc && ok; i += 1u)
                    {
                        ok = fc_ag[i] != UINT32_MAX;
                        if (ok)
                        {
                            crows[i].on = ag_plus[fc_ag[i]];
                        }
                    }
                }
            }
            else if (lf != NULL)
            {
                fclose(lf);
            }
            free(ag_plus);
            free(ag_minus);
            free(ff_ag);
            free(fp_ag);
            free(fn_ag);
            free(fc_ag);
        }
    }
    else if (cf != NULL)
    {
        fclose(cf);
    }
    return ok;
}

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

static void tgt_write_feat_table(FILE* out, const TgtRow* rows, size_t count)
{
    fprintf(out, "static const WfTargetEntry wf_target_features[%zu] = {\n", count);
    for (size_t i = 0u; i < count; i += 1u)
    {
        fprintf(out,
                "    { \"%s\", %zuu, %s, %uu, { UINT64_C(0x%016llx), UINT64_C(0x%016llx) }, { UINT64_C(0x%016llx), UINT64_C(0x%016llx) } },\n",
                rows[i].name, strlen(rows[i].name), tgt_bits_expr(rows[i].bits), (unsigned)rows[i].feat_bit,
                (unsigned long long)rows[i].on.lo, (unsigned long long)rows[i].on.hi,
                (unsigned long long)rows[i].off.lo, (unsigned long long)rows[i].off.hi);
    }
    fputs("};\n", out);
}

static void tgt_write_cpu_table(FILE* out, const TgtRow* rows, size_t count)
{
    fprintf(out, "static const WfTargetCpuEntry wf_target_cpus[%zu] = {\n", count);
    for (size_t i = 0u; i < count; i += 1u)
    {
        fprintf(out, "    { \"%s\", %zuu, %s, { UINT64_C(0x%016llx), UINT64_C(0x%016llx) } },\n",
                rows[i].name, strlen(rows[i].name), tgt_bits_expr(rows[i].bits),
                (unsigned long long)rows[i].on.lo, (unsigned long long)rows[i].on.hi);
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

                    TgtMask base_mask = { 0u, 0u };
                    TgtPostRule post_rules[16];
                    size_t post_count = 0u;
                    uint8_t bit_to_feat[128];
                    size_t bit_count = 0u;
                    if (tgt_probe_llvm_ir(clang, tmpdir, frows, nf, crows, nc, &base_mask, post_rules, &post_count, bit_to_feat, &bit_count))
                    {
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
                            fputs("// Auto-generated by src/buster/tools/dev/target_tables.c; do not hand-edit (#6793, #6252).\n", out);
                            fprintf(out, "// Generator inputs: %s | %s\n", clang_ver, llc_ver);
                            fprintf(out, "// Probed %zu candidate features -> %zu accepted (%zu feature bits); %zu candidate CPUs -> %zu accepted.\n",
                                    cand_feats.count, nf, bit_count, cand_cpus.count, nc);
                            fputs("#pragma once\n\n", out);
                            fputs("typedef struct WfTargetEntry WfTargetEntry;\n", out);
                            fputs("struct WfTargetEntry\n{\n", out);
                            fputs("    const char* name;\n", out);
                            fputs("    uint8_t len;\n", out);
                            fputs("    uint8_t bits;\n", out);
                            fputs("    uint8_t feat_bit;\n", out);
                            fputs("    WfTargetMask on;\n", out);
                            fputs("    WfTargetMask off;\n", out);
                            fputs("};\n\n", out);
                            fputs("typedef struct WfTargetCpuEntry WfTargetCpuEntry;\n", out);
                            fputs("struct WfTargetCpuEntry\n{\n", out);
                            fputs("    const char* name;\n", out);
                            fputs("    uint8_t len;\n", out);
                            fputs("    uint8_t bits;\n", out);
                            fputs("    WfTargetMask on;\n", out);
                            fputs("};\n\n", out);
                            fputs("typedef struct WfTargetPostRule WfTargetPostRule;\n", out);
                            fputs("struct WfTargetPostRule\n{\n", out);
                            fputs("    uint8_t trigger_bit;\n", out);
                            fputs("    WfTargetMask add;\n", out);
                            fputs("};\n\n", out);
                            fprintf(out, "static const WfTargetMask wf_target_x86_64_base = { UINT64_C(0x%016llx), UINT64_C(0x%016llx) };\n\n",
                                    (unsigned long long)base_mask.lo, (unsigned long long)base_mask.hi);
                            fprintf(out, "static const uint8_t wf_target_bit_to_feat[%zu] = {\n", bit_count);
                            for (size_t i = 0u; i < bit_count; i += 1u)
                            {
                                fprintf(out, "    %uu,\n", (unsigned)bit_to_feat[i]);
                            }
                            fputs("};\n\n", out);
                            fprintf(out, "static const WfTargetPostRule wf_target_post_rules[%zu] = {\n", post_count);
                            for (size_t i = 0u; i < post_count; i += 1u)
                            {
                                fprintf(out, "    { %uu, { UINT64_C(0x%016llx), UINT64_C(0x%016llx) } },\n",
                                        (unsigned)post_rules[i].trigger_bit,
                                        (unsigned long long)post_rules[i].add.lo, (unsigned long long)post_rules[i].add.hi);
                            }
                            fputs("};\n\n", out);
                            tgt_write_feat_table(out, frows, nf);
                            fputc('\n', out);
                            tgt_write_cpu_table(out, crows, nc);
                            if (out_path != NULL)
                            {
                                fclose(out);
                            }
                            status = 0;
                        }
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
