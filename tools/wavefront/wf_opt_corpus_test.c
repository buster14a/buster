// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path Opt-10.1 frozen replayable corpus & verification harness (#5520, #5525):
//   - Part 1: real -O0 scalar WFO0 mop stream from frozen sqlite3.c, frozen SHA-256 and semantic object digest.
//   - Part 2: B2 scalar-allocated WFMOP1 dumps for sqlite3.c, lvm.c and raddbg_main.c, frozen SHA-256/statistics,
//     CRC32C/schema/block/branch-target validation and real branch-distance accounting (#5523 handoff, reused #5650).
//   - Part 3: #5650's WFEVEX1 synthetic wide-EVEX/T1-T5 fixture and its LLVM MC parity object, read through the
//     existing #5650 codec and checked by the independent llvm-objdump + llvm-readobj -r semantic checker.
// Self-test synthesizes failing controls and imm8/imm32, rel8/rel32 equivalence pairs so the checker is tested
// without external corpora; corpus modes pin the frozen digests and report counts.
#define _GNU_SOURCE

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <buster/compiler/c_wavefront_opt_corpus.h>
#include <buster/compiler/c_wavefront_opt_corpus.c>
#include <buster/compiler/c_wavefront_opt_b2.h>
#include <buster/compiler/c_wavefront_opt_enc_wide.c>

// ---------------------------------------------------------------------------
// Frozen corpus manifest (pinned at base a30fafe5e, 2026-12-21)
// ---------------------------------------------------------------------------

#define BUSTER_WF_CT_SQLITE_SRC_SHA256 "0a409f1633283fa31a9126b11fbfd64a1991c5d30defad07e5745d4667f5e23d"
#define BUSTER_WF_CT_PART1_WFO0_SHA256 "8c338bad2d347b6c292d4e5d392695864c2593fef7cc5a19fe54a043389455d7"
#define BUSTER_WF_CT_PART1_OBJ_SHA256 "6db9ff945c92e94956f4004ecea408b32eddbf9aa6301cfe01005e51f289137a"
#define BUSTER_WF_CT_PART1_SEM_DIGEST "f39a709edf3d3f50d7e1e693e348916138192c5ebe0b7c4b04371f4305c629b5"
#define BUSTER_WF_CT_PART1_MOPS 295651u
#define BUSTER_WF_CT_PART1_SYMS 2824u
#define BUSTER_WF_CT_PART1_RELOCS 3983u
#define BUSTER_WF_CT_PART1_TEXT_BYTES 1115504u
#define BUSTER_WF_CT_PART1_OBJ_INSNS 265055u
#define BUSTER_WF_CT_PART1_OBJ_BRANCHES 40540u

#define BUSTER_WF_CT_PART3_FIXTURE_SHA256 "8868b05f4eb63a6b3261ab207f153d120101b0ca2b849c0ee00cc4851be9b6a8"
#define BUSTER_WF_CT_PART3_TEXT_BYTES 5135u
#define BUSTER_WF_CT_PART3_INSNS 629u
#define BUSTER_WF_CT_PART3_RELOCS 14u
#define BUSTER_WF_CT_PART3_SEM_DIGEST "8b23c054cea1807bf5e9fbcb03c1fc2ce27dffaf883454d1706f094dc68468a4"

typedef struct WfCtPart2Expect WfCtPart2Expect;
struct WfCtPart2Expect
{
    const char* kind;
    const char* sha256;
    const char* required_fn;
    uint32_t funcs;
    uint32_t syms;
    uint32_t str_used;
    uint32_t blocks;
    uint32_t pmops;
    uint32_t edge_mops;
    uint32_t size;
};

static const WfCtPart2Expect wf_ct_part2_expect[] = {
    { "sqlite3", "715bab10adf0ea0d9d27b8b9785dc1d63a0312309c0cf854ae98c0a46f93ca25", "sqlite3VdbeExec", 2544u, 4260u,
      66241u, 42113u, 235045u, 17251u, 5361713u },
    { "lvm", "9dd1edbdebf2589fdc97d959ceb2b2048fa00671a00940571747d90032dbe6d6", "luaV_execute", 32u, 116u, 1358u,
      1413u, 12606u, 866u, 257578u },
    { "raddbg", "1b46498290127aafeda78fd98eb0bd51026b39bb92714cadfe5539a4688813ee", "", 3361u, 24372u, 355277u,
      88349u, 745314u, 33381u, 16133781u },
};

// ---------------------------------------------------------------------------
// Common helpers
// ---------------------------------------------------------------------------

static bool wf_ct_write_text(const char* path, const char* text)
{
    bool ok = false;
    FILE* const fp = fopen(path, "wb");
    if (fp != NULL)
    {
        const size_t len = strlen(text);
        const bool wr = fwrite(text, 1u, len, fp) == len;
        const bool fl = ferror(fp) == 0;
        ok = fclose(fp) == 0 && wr && fl;
    }
    return ok;
}

static bool wf_ct_copy_file(const char* src, const char* dst)
{
    bool ok = false;
    size_t len = 0u;
    uint8_t* const data = wf_corpus_read_file(src, &len);
    if (data != NULL)
    {
        FILE* const fp = fopen(dst, "wb");
        if (fp != NULL)
        {
            const bool wr = len == 0u || fwrite(data, 1u, len, fp) == len;
            const bool fl = ferror(fp) == 0;
            ok = fclose(fp) == 0 && wr && fl;
        }
        free(data);
    }
    return ok;
}

static bool wf_ct_patch_byte(const char* src, const char* dst, uint64_t offset, uint8_t value)
{
    bool ok = false;
    size_t len = 0u;
    uint8_t* const data = wf_corpus_read_file(src, &len);
    if (data != NULL && offset < len)
    {
        data[offset] = value;
        FILE* const fp = fopen(dst, "wb");
        if (fp != NULL)
        {
            const bool wr = fwrite(data, 1u, len, fp) == len;
            const bool fl = ferror(fp) == 0;
            ok = fclose(fp) == 0 && wr && fl;
        }
        free(data);
    }
    return ok;
}

static void wf_ct_cleanup_dir(const char* dir)
{
    DIR* const d = opendir(dir);
    if (d != NULL)
    {
        struct dirent* de = NULL;
        while ((de = readdir(d)) != NULL)
        {
            if (strcmp(de->d_name, ".") != 0 && strcmp(de->d_name, "..") != 0)
            {
                char path[PATH_MAX];
                snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
                (void)unlink(path);
            }
        }
        closedir(d);
        (void)rmdir(dir);
    }
}

static bool wf_ct_log_has(const char* log, const char* needle)
{
    bool found = false;
    size_t len = 0u;
    uint8_t* const data = wf_corpus_read_file(log, &len);
    if (data != NULL)
    {
        found = strstr((const char*)data, needle) != NULL;
        free(data);
    }
    return found;
}

static bool wf_ct_run(char* const argv[], const char* log, char* err, size_t err_cap)
{
    const int rc = wf_corpus_run_cmd(argv, log);
    const bool ok = rc == 0;
    if (!ok)
    {
        snprintf(err, err_cap, "command '%s' failed with status %d (log %.300s)", argv[0], rc, log);
    }
    return ok;
}

static bool wf_ct_tool_or_fail(const char* what, const char* path, char* err, size_t err_cap)
{
    const bool ok = path != NULL && path[0] != '\0';
    if (!ok)
    {
        snprintf(err, err_cap, "required external tool %s was not found", what);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Part 2: WFMOP1 schema, CRC32C, branch-target and branch-distance validation
// ---------------------------------------------------------------------------

typedef struct WfCtWfmopStats WfCtWfmopStats;
struct WfCtWfmopStats
{
    uint32_t funcs;
    uint32_t syms;
    uint32_t str_used;
    uint32_t blocks;
    uint32_t pmops;
    uint32_t edge_mops;
    uint32_t branches;
    uint32_t backward_branches;
    uint32_t rel8_candidates;
    uint32_t direct_calls;
    uint64_t max_branch_pmops;
    uint64_t total_branch_pmops;
};

static bool wf_ct_reg_valid(uint8_t r)
{
    return r == BUSTER_WF_B2_REG_NONE || r < BUSTER_WF_B2_PHYS_REG_COUNT;
}

static bool wf_ct_range(uint64_t off, uint64_t size, uint64_t total)
{
    return off <= total && size <= total - off;
}

static uint32_t wf_ct_rd_u32(const uint8_t* p, uint64_t index)
{
    uint32_t v = 0u;
    memcpy(&v, p + index * 4u, sizeof(v));
    return v;
}

static uint32_t wf_ct_rd_u32_raw(const uint8_t* p)
{
    uint32_t v = 0u;
    memcpy(&v, p, sizeof(v));
    return v;
}

static bool wf_ct_verify_wfmop(const char* path, const WfCtPart2Expect* expect, WfCtWfmopStats* out, char* err,
                               size_t err_cap)
{
    bool ok = false;
    memset(out, 0, sizeof(*out));
    size_t len = 0u;
    uint8_t* const buf = wf_corpus_read_file(path, &len);
    if (buf == NULL || len < sizeof(WfOptMopBinHdr))
    {
        snprintf(err, err_cap, "cannot read WFMOP1 '%s'", path);
    }
    else if (memcmp(buf, "WFMOMOP1", 8u) != 0)
    {
        snprintf(err, err_cap, "bad WFMOP1 magic in '%s'", path);
    }
    else
    {
        WfOptMopBinHdr hdr;
        memcpy(&hdr, buf, sizeof(hdr));
        if (hdr.version != BUSTER_WF_MOP_BIN_VERSION)
        {
            snprintf(err, err_cap, "bad WFMOP1 version %u", hdr.version);
        }
        else if (hdr.crc32c != wf_corpus_crc32c(buf + sizeof(hdr), len - sizeof(hdr)))
        {
            snprintf(err, err_cap, "WFMOP1 CRC32C mismatch in '%s' (header %08x)", path, hdr.crc32c);
        }
        else if (expect != NULL && (hdr.func_count != expect->funcs || hdr.sym_count != expect->syms ||
                                    hdr.str_used != expect->str_used || hdr.total_blocks != expect->blocks ||
                                    hdr.total_pmops != expect->pmops || hdr.total_edge_mops != expect->edge_mops))
        {
            snprintf(err, err_cap, "WFMOP1 header stats differ from frozen %s manifest", expect->kind);
        }
        else
        {
            const uint64_t sym_bytes = (uint64_t)hdr.sym_count * sizeof(WfOptSymbol);
            const uint64_t str_bytes = hdr.str_used;
            uint64_t off = sizeof(WfOptMopBinHdr) + sym_bytes + str_bytes;
            bool schema_ok = wf_ct_range(sizeof(WfOptMopBinHdr), sym_bytes + str_bytes, len);
            if (schema_ok)
            {
                const WfOptSymbol* const syms = (const WfOptSymbol*)(const void*)(buf + sizeof(WfOptMopBinHdr));
                const char* const str = (const char*)(const void*)(buf + sizeof(WfOptMopBinHdr) + sym_bytes);
                for (uint32_t si = 0u; si < hdr.sym_count && schema_ok; si += 1u)
                {
                    schema_ok = (uint64_t)syms[si].name_off + syms[si].name_len <= str_bytes;
                }
                bool required_seen = expect == NULL || expect->required_fn[0] == '\0';
                uint64_t tot_blocks = 0u;
                uint64_t tot_pmops = 0u;
                uint64_t tot_edge = 0u;
                for (uint32_t fi = 0u; fi < hdr.func_count && schema_ok; fi += 1u)
                {
                    if (!wf_ct_range(off, sizeof(WfOptMopBinFuncHdr), len))
                    {
                        schema_ok = false;
                        break;
                    }
                    WfOptMopBinFuncHdr fh;
                    memcpy(&fh, buf + off, sizeof(fh));
                    off += sizeof(fh);
                    if (fh.sym_id >= hdr.sym_count)
                    {
                        snprintf(err, err_cap, "WFMOP1 function %u has out-of-range sym_id", fi);
                        schema_ok = false;
                        break;
                    }
                    if (expect != NULL && expect->required_fn[0] != '\0')
                    {
                        const WfOptSymbol* const fs = &syms[fh.sym_id];
                        if (fs->name_len == strlen(expect->required_fn) &&
                            memcmp(str + fs->name_off, expect->required_fn, fs->name_len) == 0)
                        {
                            required_seen = true;
                        }
                    }
                    const uint64_t nb = fh.block_count;
                    const uint64_t ns = fh.succ_count;
                    const uint64_t np = fh.pmop_count;
                    const uint64_t ne = fh.edge_mop_count;
                    const uint64_t bytes_arrays = (nb * 2u + ns * 3u) * 4u + (np + ne) * sizeof(WfOptPhysMop);
                    if (nb == 0u || nb > (UINT32_MAX / 2u) || ns > UINT32_MAX / 2u || np > UINT32_MAX ||
                        ne > UINT32_MAX || !wf_ct_range(off, bytes_arrays, len))
                    {
                        snprintf(err, err_cap, "WFMOP1 function %u arrays exceed file bounds", fi);
                        schema_ok = false;
                        break;
                    }
                    const uint8_t* p = buf + off;
                    const uint8_t* const bb_off_bytes = p;
                    p += nb * 4u;
                    const uint8_t* const bb_cnt_bytes = p;
                    p += nb * 4u;
                    const uint8_t* const succs_bytes = p;
                    p += ns * 4u;
                    const uint8_t* const edge_off_bytes = p;
                    p += ns * 4u;
                    const uint8_t* const edge_cnt_bytes = p;
                    p += ns * 4u;
                    const uint8_t* const pmop_bytes = p;
                    p += np * sizeof(WfOptPhysMop);
                    const uint8_t* const edge_bytes = p;
                    off += bytes_arrays;
                    uint64_t bb_sum = 0u;
                    for (uint32_t b = 0u; b < fh.block_count && schema_ok; b += 1u)
                    {
                        const uint32_t bo = wf_ct_rd_u32(bb_off_bytes, b);
                        const uint32_t bc = wf_ct_rd_u32(bb_cnt_bytes, b);
                        if (bo > fh.pmop_count || bc > fh.pmop_count - bo)
                        {
                            snprintf(err, err_cap, "WFMOP1 function %u block %u pmop slice out of range", fi, b);
                            schema_ok = false;
                        }
                        else
                        {
                            bb_sum += bc;
                        }
                    }
                    if (schema_ok && bb_sum != fh.pmop_count)
                    {
                        snprintf(err, err_cap, "WFMOP1 function %u block pmop counts sum %llu != %u", fi,
                                 (unsigned long long)bb_sum, fh.pmop_count);
                        schema_ok = false;
                    }
                    if (schema_ok)
                    {
                        for (uint32_t s = 0u; s < fh.succ_count && schema_ok; s += 1u)
                        {
                            const uint32_t sv = wf_ct_rd_u32(succs_bytes, s);
                            if (sv >= fh.block_count)
                            {
                                snprintf(err, err_cap, "WFMOP1 function %u successor %u target %u out of range", fi, s,
                                         sv);
                                schema_ok = false;
                            }
                        }
                    }
                    uint64_t ep_sum = 0u;
                    for (uint32_t e = 0u; e < fh.succ_count && schema_ok; e += 1u)
                    {
                        const uint32_t eo = wf_ct_rd_u32(edge_off_bytes, e);
                        const uint32_t ec = wf_ct_rd_u32(edge_cnt_bytes, e);
                        if (eo > fh.edge_mop_count || ec > fh.edge_mop_count - eo)
                        {
                            snprintf(err, err_cap, "WFMOP1 function %u edge %u mop slice out of range", fi, e);
                            schema_ok = false;
                        }
                        else
                        {
                            ep_sum += ec;
                        }
                    }
                    if (schema_ok && ep_sum != fh.edge_mop_count)
                    {
                        snprintf(err, err_cap, "WFMOP1 function %u edge mop counts sum %llu != %u", fi,
                                 (unsigned long long)ep_sum, fh.edge_mop_count);
                        schema_ok = false;
                    }
                    for (uint32_t b = 0u; b < fh.block_count && schema_ok; b += 1u)
                    {
                        const uint32_t bo = wf_ct_rd_u32(bb_off_bytes, b);
                        const uint32_t bc = wf_ct_rd_u32(bb_cnt_bytes, b);
                        for (uint32_t mi = 0u; mi < bc && schema_ok; mi += 1u)
                        {
                            WfOptPhysMop pm;
                            memcpy(&pm, pmop_bytes + ((uint64_t)bo + mi) * sizeof(WfOptPhysMop), sizeof(pm));
                            if (pm.op >= WF_MOP2_OP_COUNT || !wf_ct_reg_valid(pm.dst_reg) ||
                                !wf_ct_reg_valid(pm.src0_reg) || !wf_ct_reg_valid(pm.src1_reg) ||
                                !wf_ct_reg_valid(pm.idx_reg))
                            {
                                snprintf(err, err_cap, "WFMOP1 function %u block %u mop %u has invalid op/reg", fi, b,
                                         mi);
                                schema_ok = false;
                                break;
                            }
                            const uint32_t pos = bo + mi;
                            if (pm.op == WF_MOP2_JMP || pm.op == WF_MOP2_JCC)
                            {
                                const uint32_t t0 = (uint32_t)pm.disp;
                                const uint32_t t1 = pm.op == WF_MOP2_JCC ? (uint32_t)pm.imm32 : t0;
                                if (t0 >= fh.block_count || t1 >= fh.block_count)
                                {
                                    snprintf(err, err_cap,
                                             "WFMOP1 function %u block %u %s target (%u,%u) >= block_count %u", fi, b,
                                             pm.op == WF_MOP2_JMP ? "JMP" : "JCC", t0, t1, fh.block_count);
                                    schema_ok = false;
                                    break;
                                }
                                const int64_t delta = (int64_t)wf_ct_rd_u32(bb_off_bytes, t0) - (int64_t)pos;
                                const uint64_t abs_delta = (uint64_t)(delta < 0 ? -delta : delta);
                                out->branches += 1u;
                                if (delta <= 0)
                                {
                                    out->backward_branches += 1u;
                                }
                                if (abs_delta <= 16u)
                                {
                                    out->rel8_candidates += 1u;
                                }
                                out->total_branch_pmops += abs_delta;
                                if (abs_delta > out->max_branch_pmops)
                                {
                                    out->max_branch_pmops = abs_delta;
                                }
                            }
                            else if (pm.op == WF_MOP2_CALL_REL)
                            {
                                out->direct_calls += 1u;
                            }
                        }
                    }
                    for (uint32_t ei = 0u; ei < fh.edge_mop_count && schema_ok; ei += 1u)
                    {
                        WfOptPhysMop pm;
                        memcpy(&pm, edge_bytes + (uint64_t)ei * sizeof(WfOptPhysMop), sizeof(pm));
                        if (pm.op >= WF_MOP2_OP_COUNT || !wf_ct_reg_valid(pm.dst_reg) ||
                            !wf_ct_reg_valid(pm.src0_reg) || !wf_ct_reg_valid(pm.src1_reg) ||
                            !wf_ct_reg_valid(pm.idx_reg))
                        {
                            snprintf(err, err_cap, "WFMOP1 function %u edge mop %u has invalid op/reg", fi, ei);
                            schema_ok = false;
                        }
                    }
                    tot_blocks += fh.block_count;
                    tot_pmops += fh.pmop_count;
                    tot_edge += fh.edge_mop_count;
                    out->funcs += 1u;
                }
                if (schema_ok && off != len)
                {
                    snprintf(err, err_cap, "WFMOP1 '%s' has %llu trailing bytes", path, (unsigned long long)(len - off));
                    schema_ok = false;
                }
                if (schema_ok && (tot_blocks != hdr.total_blocks || tot_pmops != hdr.total_pmops ||
                                  tot_edge != hdr.total_edge_mops))
                {
                    snprintf(err, err_cap, "WFMOP1 totals do not match per-function sums");
                    schema_ok = false;
                }
                if (schema_ok && !required_seen)
                {
                    snprintf(err, err_cap, "WFMOP1 '%s' is missing required function '%s'", path, expect->required_fn);
                    schema_ok = false;
                }
                if (schema_ok)
                {
                    out->syms = hdr.sym_count;
                    out->str_used = hdr.str_used;
                    out->blocks = hdr.total_blocks;
                    out->pmops = hdr.total_pmops;
                    out->edge_mops = hdr.total_edge_mops;
                    ok = true;
                }
            }
            else
            {
                snprintf(err, err_cap, "WFMOP1 symbol/string tables exceed file bounds");
            }
        }
    }
    free(buf);
    return ok;
}

// ---------------------------------------------------------------------------
// Part 1: frozen -O0 sqlite3.c mop stream and decoded object
// ---------------------------------------------------------------------------

static bool wf_ct_verify_part1(const char* wf_bin, const char* corpus, const char* work, const char* objdump_bin,
                               const char* readobj_bin, bool quiet, char* err, size_t err_cap)
{
    bool ok = false;
    char stream[PATH_MAX], obj[PATH_MAX], src[PATH_MAX], inc[PATH_MAX + 16], log[PATH_MAX], semerr[512];
    snprintf(stream, sizeof(stream), "%s/sqlite3.wfo0", work);
    snprintf(obj, sizeof(obj), "%s/sqlite3.o", work);
    snprintf(src, sizeof(src), "%s/sqlite/sqlite3.c", corpus);
    snprintf(inc, sizeof(inc), "-I%s/sqlite", corpus);
    snprintf(log, sizeof(log), "%s/part1_wf.log", work);
    char* const av[] = { (char*)wf_bin, "--dump-mops", stream, "-c", inc, "-DSQLITE_THREADSAFE=0",
                         "-DSQLITE_OMIT_LOAD_EXTENSION=1", "-w", src, "-o", obj, NULL };
    if (!wf_ct_run(av, log, err, err_cap))
    {
    }
    else
    {
        char src_hex[65], stream_hex[65], obj_hex[65], sem_text[65];
        if (!wf_corpus_sha256_file(src, src_hex) || strcmp(src_hex, BUSTER_WF_CT_SQLITE_SRC_SHA256) != 0)
        {
            snprintf(err, err_cap, "frozen sqlite3.c SHA-256 mismatch (got %s)", src_hex);
        }
        else if (!wf_corpus_sha256_file(stream, stream_hex) || strcmp(stream_hex, BUSTER_WF_CT_PART1_WFO0_SHA256) != 0)
        {
            snprintf(err, err_cap, "WFO0 stream SHA-256 mismatch (got %s)", stream_hex);
        }
        else if (!wf_corpus_sha256_file(obj, obj_hex) || strcmp(obj_hex, BUSTER_WF_CT_PART1_OBJ_SHA256) != 0)
        {
            snprintf(err, err_cap, "part1 object SHA-256 mismatch (got %s)", obj_hex);
        }
        else
        {
            WfCorpusO0Hdr hdr;
            WfCorpusO0Sym* syms = NULL;
            uint8_t* str = NULL;
            WfCorpusO0Reloc* relocs = NULL;
            uint64_t* mops = NULL;
            if (!wf_corpus_o0_read(stream, &hdr, &syms, &str, &relocs, &mops))
            {
                snprintf(err, err_cap, "WFO0 stream failed the container/CRC32C check");
            }
            else if (hdr.mop_count != BUSTER_WF_CT_PART1_MOPS || hdr.sym_count != BUSTER_WF_CT_PART1_SYMS ||
                     hdr.reloc_count != BUSTER_WF_CT_PART1_RELOCS || hdr.text_bytes != BUSTER_WF_CT_PART1_TEXT_BYTES)
            {
                snprintf(err, err_cap, "WFO0 header stats differ from frozen manifest");
            }
            else
            {
                bool mops_ok = true;
                for (uint32_t mi = 0u; mi < hdr.mop_count && mops_ok; mi += 1u)
                {
                    const uint32_t op = (uint32_t)(mops[mi] & 0x3fu);
                    const uint32_t flags = (uint32_t)((mops[mi] >> 20) & 0xfu);
                    mops_ok = op < 64u && (flags & ~15u) == 0u;
                }
                if (!mops_ok)
                {
                    snprintf(err, err_cap, "WFO0 contains an invalid packed WfMop");
                }
                else
                {
                    WfCorpusObj obj_sem;
                    if (!wf_corpus_build_obj(obj, objdump_bin, readobj_bin, work, &obj_sem, semerr, sizeof(semerr)))
                    {
                        snprintf(err, err_cap, "part1 object external decode failed: %s", semerr);
                    }
                    else if (strcmp(obj_sem.digest, BUSTER_WF_CT_PART1_SEM_DIGEST) != 0)
                    {
                        snprintf(err, err_cap, "part1 object semantic digest mismatch (got %s)", obj_sem.digest);
                    }
                    else if (obj_sem.total_insns != BUSTER_WF_CT_PART1_OBJ_INSNS ||
                             obj_sem.total_branches != BUSTER_WF_CT_PART1_OBJ_BRANCHES ||
                             obj_sem.total_relocs != BUSTER_WF_CT_PART1_RELOCS || obj_sem.text_bytes != BUSTER_WF_CT_PART1_TEXT_BYTES)
                    {
                        snprintf(err, err_cap,
                                 "part1 decoded stats mismatch (insns=%u branches=%u relocs=%u text=%llu)",
                                 obj_sem.total_insns, obj_sem.total_branches, obj_sem.total_relocs,
                                 (unsigned long long)obj_sem.text_bytes);
                    }
                    else
                    {
                        (void)snprintf(sem_text, sizeof(sem_text), "%s", obj_sem.digest);
                        if (!quiet)
                        {
                            printf("[part1] PASS: sqlite3.c WFO0 mops=%u syms=%u relocs=%u text=%u B; "
                                   "decoded insns=%u branches=%u relocs=%u sha256=%s sem-sha256=%s\n",
                                   hdr.mop_count, hdr.sym_count, hdr.reloc_count, hdr.text_bytes,
                                   obj_sem.total_insns, obj_sem.total_branches, obj_sem.total_relocs, stream_hex,
                                   sem_text);
                        }
                        ok = true;
                    }
                    wf_corpus_obj_free(&obj_sem);
                }
            }
            free(syms);
            free(str);
            free(relocs);
            free(mops);
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Part 3: #5650 WFEVEX1 fixture, LLVM MC object and independent decode
// ---------------------------------------------------------------------------

static bool wf_ct_verify_part3(const char* enc_test_bin, const char* clang_bin, const char* objdump_bin,
                               const char* readobj_bin, const char* work, bool quiet, char* err, size_t err_cap)
{
    bool ok = false;
    char fixture[PATH_MAX], cand[PATH_MAX], asm_path[PATH_MAX], oracle[PATH_MAX], log[PATH_MAX];
    snprintf(fixture, sizeof(fixture), "%s/synthetic.wfevex", work);
    snprintf(cand, sizeof(cand), "%s/synthetic_cand.o", work);
    snprintf(asm_path, sizeof(asm_path), "%s/synthetic.s", work);
    snprintf(oracle, sizeof(oracle), "%s/synthetic_oracle.o", work);
    snprintf(log, sizeof(log), "%s/part3_enc_test.log", work);
    char* const av_enc[] = { (char*)enc_test_bin, "--clang", (char*)clang_bin, "--dump-fixture", fixture, "--dump-obj",
                             cand, "--dump-asm", asm_path, "--quiet", NULL };
    char* const av_asm[] = { (char*)clang_bin, "-c", "-target", "x86_64-unknown-linux-gnu", "-march=znver5", "-x",
                             "assembler", asm_path, "-o", oracle, NULL };
    if (!wf_ct_run(av_enc, log, err, err_cap))
    {
    }
    else if (!wf_ct_run(av_asm, log, err, err_cap))
    {
    }
    else
    {
        char fix_hex[65];
        uint64_t isa = 0u;
        WfWideEncInsn* insns = NULL;
        uint32_t count = 0u;
        char** syms = NULL;
        uint32_t sym_count = 0u;
        if (!wf_corpus_sha256_file(fixture, fix_hex) || strcmp(fix_hex, BUSTER_WF_CT_PART3_FIXTURE_SHA256) != 0)
        {
            snprintf(err, err_cap, "WFEVEX1 fixture SHA-256 mismatch (got %s)", fix_hex);
        }
        else if (!wf_wide_enc_fixture_read(fixture, &isa, &insns, &count, &syms, &sym_count) || count != BUSTER_WF_CT_PART3_INSNS ||
                 isa == 0u || sym_count != 3u)
        {
            snprintf(err, err_cap, "WFEVEX1 fixture decode mismatch (count=%u syms=%u)", count, sym_count);
        }
        else
        {
            WfCorpusObj cobj;
            WfCorpusObj oobj;
            char serr[512];
            if (!wf_corpus_build_obj(cand, objdump_bin, readobj_bin, work, &cobj, serr, sizeof(serr)))
            {
                snprintf(err, err_cap, "part3 candidate object decode failed: %s", serr);
            }
            else if (!wf_corpus_build_obj(oracle, objdump_bin, readobj_bin, work, &oobj, serr, sizeof(serr)))
            {
                snprintf(err, err_cap, "part3 LLVM MC oracle object decode failed: %s", serr);
                wf_corpus_obj_free(&cobj);
            }
            else if (!wf_corpus_obj_compare(&oobj, &cobj, serr, sizeof(serr)))
            {
                snprintf(err, err_cap, "part3 semantic parity failed: %s", serr);
                wf_corpus_obj_free(&cobj);
                wf_corpus_obj_free(&oobj);
            }
            else if (strcmp(cobj.digest, BUSTER_WF_CT_PART3_SEM_DIGEST) != 0 ||
                     cobj.text_bytes != BUSTER_WF_CT_PART3_TEXT_BYTES || cobj.total_insns != BUSTER_WF_CT_PART3_INSNS ||
                     cobj.total_relocs != BUSTER_WF_CT_PART3_RELOCS)
            {
                snprintf(err, err_cap, "part3 decoded stats/digest differ from frozen manifest");
                wf_corpus_obj_free(&cobj);
                wf_corpus_obj_free(&oobj);
            }
            else
            {
                if (!quiet)
                {
                    printf("[part3] PASS: WFEVEX1 insns=%u text=%llu B relocs=%u syms=%u sha256=%s sem-sha256=%s\n", count,
                           (unsigned long long)cobj.text_bytes, cobj.total_relocs, sym_count, fix_hex, cobj.digest);
                }
                ok = true;
                wf_corpus_obj_free(&cobj);
                wf_corpus_obj_free(&oobj);
            }
        }
        free(insns);
        if (syms != NULL)
        {
            for (uint32_t si = 0u; si < sym_count; si += 1u)
            {
                free(syms[si]);
            }
            free(syms);
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Self-test: container, WFMOP1 and external decoder failing controls
// ---------------------------------------------------------------------------

typedef struct WfCtBuf WfCtBuf;
struct WfCtBuf
{
    uint8_t* data;
    size_t len;
    size_t cap;
    bool ok;
};

static void wf_ct_buf_init(WfCtBuf* b)
{
    memset(b, 0, sizeof(*b));
    b->ok = true;
}

static void wf_ct_buf_append(WfCtBuf* b, const void* src, size_t len)
{
    if (b->ok && b->len + len > b->cap)
    {
        size_t ncap = b->cap == 0u ? 1024u : b->cap * 2u;
        while (ncap < b->len + len)
        {
            ncap *= 2u;
        }
        uint8_t* const grown = (uint8_t*)realloc(b->data, ncap);
        if (grown != NULL)
        {
            b->data = grown;
            b->cap = ncap;
        }
        else
        {
            b->ok = false;
            b->len = 0u;
        }
    }
    if (b->ok)
    {
        if (len != 0u)
        {
            memcpy(b->data + b->len, src, len);
        }
        b->len += len;
    }
}

static bool wf_ct_buf_write(WfCtBuf* b, const char* path)
{
    bool ok = false;
    if (b->ok)
    {
        FILE* const fp = fopen(path, "wb");
        if (fp != NULL)
        {
            const bool wr = b->len == 0u || fwrite(b->data, 1u, b->len, fp) == b->len;
            const bool fl = ferror(fp) == 0;
            ok = fclose(fp) == 0 && wr && fl;
        }
    }
    return ok;
}

static void wf_ct_buf_free(WfCtBuf* b)
{
    free(b->data);
    memset(b, 0, sizeof(*b));
}

static bool wf_ct_make_synthetic_wfmop(const char* path)
{
    bool ok = false;
    WfCtBuf payload;
    wf_ct_buf_init(&payload);
    WfOptSymbol sym;
    memset(&sym, 0, sizeof(sym));
    sym.name_off = 0u;
    sym.name_len = 1u;
    sym.kind = WF_IR_SYM_FUNC_DEF;
    wf_ct_buf_append(&payload, &sym, sizeof(sym));
    wf_ct_buf_append(&payload, "f", 1u);
    WfOptMopBinFuncHdr fh;
    memset(&fh, 0, sizeof(fh));
    fh.sym_id = 0u;
    fh.block_count = 2u;
    fh.succ_count = 2u;
    fh.pmop_count = 2u;
    fh.edge_mop_count = 0u;
    wf_ct_buf_append(&payload, &fh, sizeof(fh));
    const uint32_t bb_off[2] = { 0u, 1u };
    const uint32_t bb_cnt[2] = { 1u, 1u };
    const uint32_t succs[2] = { 1u, 0u };
    const uint32_t edge_off[2] = { 0u, 0u };
    const uint32_t edge_cnt[2] = { 0u, 0u };
    wf_ct_buf_append(&payload, bb_off, sizeof(bb_off));
    wf_ct_buf_append(&payload, bb_cnt, sizeof(bb_cnt));
    wf_ct_buf_append(&payload, succs, sizeof(succs));
    wf_ct_buf_append(&payload, edge_off, sizeof(edge_off));
    wf_ct_buf_append(&payload, edge_cnt, sizeof(edge_cnt));
    WfOptPhysMop pm0;
    memset(&pm0, 0, sizeof(pm0));
    pm0.op = WF_MOP2_JCC;
    pm0.width = 1u;
    pm0.cc_scale = wf_b2_pack_cc_scale(4u, 0u, false);
    pm0.dst_reg = BUSTER_WF_B2_REG_NONE;
    pm0.src0_reg = BUSTER_WF_B2_REG_NONE;
    pm0.src1_reg = BUSTER_WF_B2_REG_NONE;
    pm0.idx_reg = BUSTER_WF_B2_REG_NONE;
    pm0.disp = 1;
    pm0.imm32 = 1;
    WfOptPhysMop pm1;
    memset(&pm1, 0, sizeof(pm1));
    pm1.op = WF_MOP2_JMP;
    pm1.width = 0u;
    pm1.dst_reg = BUSTER_WF_B2_REG_NONE;
    pm1.src0_reg = BUSTER_WF_B2_REG_NONE;
    pm1.src1_reg = BUSTER_WF_B2_REG_NONE;
    pm1.idx_reg = BUSTER_WF_B2_REG_NONE;
    pm1.disp = 0;
    wf_ct_buf_append(&payload, &pm0, sizeof(pm0));
    wf_ct_buf_append(&payload, &pm1, sizeof(pm1));
    WfOptMopBinHdr hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic0 = BUSTER_WF_MOP_BIN_MAGIC0;
    hdr.magic1 = BUSTER_WF_MOP_BIN_MAGIC1;
    hdr.version = BUSTER_WF_MOP_BIN_VERSION;
    hdr.func_count = 1u;
    hdr.sym_count = 1u;
    hdr.str_used = 1u;
    hdr.total_blocks = 2u;
    hdr.total_pmops = 2u;
    hdr.total_edge_mops = 0u;
    hdr.crc32c = wf_corpus_crc32c(payload.data, payload.len);
    WfCtBuf whole;
    wf_ct_buf_init(&whole);
    wf_ct_buf_append(&whole, &hdr, sizeof(hdr));
    wf_ct_buf_append(&whole, payload.data, payload.len);
    ok = whole.ok && wf_ct_buf_write(&whole, path);
    wf_ct_buf_free(&whole);
    wf_ct_buf_free(&payload);
    return ok;
}

static bool wf_ct_test_object_pair(const char* work, const char* clang_bin, const char* objdump_bin,
                                   const char* readobj_bin, const char* tag, const char* asm_a, const char* asm_b,
                                   bool want_equal, char* err, size_t err_cap)
{
    bool ok = false;
    char a_s[PATH_MAX], b_s[PATH_MAX], a_o[PATH_MAX], b_o[PATH_MAX], log[PATH_MAX];
    snprintf(a_s, sizeof(a_s), "%s/%s_a.s", work, tag);
    snprintf(b_s, sizeof(b_s), "%s/%s_b.s", work, tag);
    snprintf(a_o, sizeof(a_o), "%s/%s_a.o", work, tag);
    snprintf(b_o, sizeof(b_o), "%s/%s_b.o", work, tag);
    snprintf(log, sizeof(log), "%s/%s_asm.log", work, tag);
    char* const av_a[] = { (char*)clang_bin, "-c", "-x", "assembler", a_s, "-o", a_o, NULL };
    char* const av_b[] = { (char*)clang_bin, "-c", "-x", "assembler", b_s, "-o", b_o, NULL };
    if (wf_ct_write_text(a_s, asm_a) && wf_ct_write_text(b_s, asm_b) && wf_ct_run(av_a, log, err, err_cap) &&
        wf_ct_run(av_b, log, err, err_cap))
    {
        WfCorpusObj oa;
        WfCorpusObj ob;
        char serr[512];
        if (!wf_corpus_build_obj(a_o, objdump_bin, readobj_bin, work, &oa, serr, sizeof(serr)))
        {
            snprintf(err, err_cap, "%s object A decode failed: %s", tag, serr);
        }
        else if (!wf_corpus_build_obj(b_o, objdump_bin, readobj_bin, work, &ob, serr, sizeof(serr)))
        {
            snprintf(err, err_cap, "%s object B decode failed: %s", tag, serr);
            wf_corpus_obj_free(&oa);
        }
        else
        {
            const bool equal = wf_corpus_obj_compare(&oa, &ob, serr, sizeof(serr));
            if (equal != want_equal)
            {
                snprintf(err, err_cap, "%s semantic compare returned %d, want %d (%s)", tag, equal ? 1 : 0,
                         want_equal ? 1 : 0, serr);
            }
            else
            {
                ok = true;
            }
            wf_corpus_obj_free(&oa);
            wf_corpus_obj_free(&ob);
        }
    }
    return ok;
}

static bool wf_ct_test_mutation(const char* work, const char* src_obj, const char* objdump_bin,
                                const char* readobj_bin, uint8_t value, bool want_build_fail, char* err,
                                size_t err_cap)
{
    bool ok = false;
    WfCorpusElfInfo info;
    if (!wf_corpus_elf_parse(src_obj, &info))
    {
        snprintf(err, err_cap, "mutation source ELF parse failed");
    }
    else
    {
        char mut[PATH_MAX], log[PATH_MAX];
        snprintf(mut, sizeof(mut), "%s/mutated.o", work);
        snprintf(log, sizeof(log), "%s/mutated.log", work);
        if (wf_ct_patch_byte(src_obj, mut, info.text_offset, value))
        {
            WfCorpusObj a;
            WfCorpusObj b;
            char serr[512];
            const bool pa = wf_corpus_build_obj(src_obj, objdump_bin, readobj_bin, work, &a, serr, sizeof(serr));
            const bool pb = wf_corpus_build_obj(mut, objdump_bin, readobj_bin, work, &b, serr, sizeof(serr));
            if (!pa)
            {
                snprintf(err, err_cap, "mutation source did not decode: %s", serr);
            }
            else if (!pb)
            {
                ok = want_build_fail;
                if (!ok)
                {
                    snprintf(err, err_cap, "mutation %02x caused a decode error, expected semantic difference", value);
                }
            }
            else
            {
                const bool eq = wf_corpus_obj_compare(&a, &b, serr, sizeof(serr));
                ok = !want_build_fail && !eq;
                if (!ok)
                {
                    snprintf(err, err_cap, "mutation %02x was %s (want_build_fail=%d)", value, eq ? "equivalent" : "different",
                             want_build_fail ? 1 : 0);
                }
            }
            if (pa)
            {
                wf_corpus_obj_free(&a);
            }
            if (pb)
            {
                wf_corpus_obj_free(&b);
            }
            if (!ok && !want_build_fail)
            {
                snprintf(err, err_cap, "mutated object was not rejected or unexpectedly accepted");
            }
        }
        free(info.funcs);
        free(info.text_data);
    }
    return ok;
}

static bool wf_ct_self_test(const char* clang_bin, const char* objdump_bin, const char* readobj_bin, const char* work,
                            bool quiet, char* err, size_t err_cap)
{
    bool ok = true;
    // SHA-256 and CRC32C known-answer vectors.
    {
        static const uint8_t abc[] = { 'a', 'b', 'c' };
        WfCorpusSha256 sha;
        wf_corpus_sha256_init(&sha);
        wf_corpus_sha256_update(&sha, abc, 3u);
        uint8_t dig[32];
        char hex[65];
        wf_corpus_sha256_final(&sha, dig);
        wf_corpus_hex(dig, 32u, hex);
        if (strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") != 0)
        {
            snprintf(err, err_cap, "self-test SHA-256(\"abc\") mismatch");
            ok = false;
        }
        else if (wf_corpus_crc32c((const uint8_t*)"123456789", 9u) != 0xe3069283u)
        {
            snprintf(err, err_cap, "self-test CRC32C check vector mismatch");
            ok = false;
        }
    }
    // WFO0 container roundtrip and corruption controls.
    if (ok)
    {
        char wpath[PATH_MAX];
        snprintf(wpath, sizeof(wpath), "%s/roundtrip.wfo0", work);
        const uint8_t str[] = "sym";
        WfCorpusO0Sym syms[1];
        memset(syms, 0, sizeof(syms));
        syms[0].name_off = 0u;
        syms[0].name_len = 3u;
        syms[0].shndx = 1u;
        syms[0].bind = 1u;
        syms[0].type = 2u;
        const WfCorpusO0Reloc rel = { .offset = 2u, .sym_idx = 0u, .type = 2u, .addend = -4 };
        const uint64_t mops[2] = { UINT64_C(0x00123456), UINT64_C(0x00000001) };
        if (!wf_corpus_o0_write(wpath, mops, 2u, syms, 1u, str, 3u, &rel, 1u, 8u))
        {
            snprintf(err, err_cap, "self-test WFO0 write failed");
            ok = false;
        }
        else
        {
            WfCorpusO0Hdr hdr;
            WfCorpusO0Sym* rsyms = NULL;
            uint8_t* rstr = NULL;
            WfCorpusO0Reloc* rrel = NULL;
            uint64_t* rmops = NULL;
            if (!wf_corpus_o0_read(wpath, &hdr, &rsyms, &rstr, &rrel, &rmops) || hdr.mop_count != 2u ||
                hdr.sym_count != 1u || hdr.reloc_count != 1u || memcmp(rmops, mops, sizeof(mops)) != 0 ||
                memcmp(rstr, str, 3u) != 0 || rrel[0].addend != -4)
            {
                snprintf(err, err_cap, "self-test WFO0 roundtrip mismatch");
                ok = false;
            }
            free(rsyms);
            free(rstr);
            free(rrel);
            free(rmops);
        }
        if (ok)
        {
            WfCorpusO0Hdr hdr;
            WfCorpusO0Sym* rsyms = NULL;
            uint8_t* rstr = NULL;
            WfCorpusO0Reloc* rrel = NULL;
            uint64_t* rmops = NULL;
            char mut[PATH_MAX];
            snprintf(mut, sizeof(mut), "%s/roundtrip_corrupt.wfo0", work);
            if (!wf_ct_patch_byte(wpath, mut, 20u, 0x55u) ||
                wf_corpus_o0_read(mut, &hdr, &rsyms, &rstr, &rrel, &rmops))
            {
                snprintf(err, err_cap, "self-test WFO0 CRC corruption was accepted");
                ok = false;
            }
            free(rsyms);
            free(rstr);
            free(rrel);
            free(rmops);
        }
    }
    // WFMOP1 schema/branch validator positive + corruption controls.
    if (ok)
    {
        char wfpath[PATH_MAX];
        snprintf(wfpath, sizeof(wfpath), "%s/synthetic.wfmop", work);
        if (!wf_ct_make_synthetic_wfmop(wfpath))
        {
            snprintf(err, err_cap, "self-test synthetic WFMOP1 write failed");
            ok = false;
        }
        else
        {
            WfCtWfmopStats stats;
            char verr[512];
            if (!wf_ct_verify_wfmop(wfpath, NULL, &stats, verr, sizeof(verr)) || stats.funcs != 1u ||
                stats.blocks != 2u || stats.pmops != 2u || stats.branches != 2u || stats.backward_branches != 1u ||
                stats.rel8_candidates != 2u)
            {
                snprintf(err, err_cap, "self-test synthetic WFMOP1 validation failed: %s", verr);
                ok = false;
            }
            else
            {
                char mut[PATH_MAX];
                snprintf(mut, sizeof(mut), "%s/synthetic_bad.wfmop", work);
                WfCtWfmopStats bad;
                if (!wf_ct_patch_byte(wfpath, mut, 20u, 0x55u) ||
                    wf_ct_verify_wfmop(mut, NULL, &bad, verr, sizeof(verr)))
                {
                    snprintf(err, err_cap, "self-test WFMOP1 CRC corruption was accepted");
                    ok = false;
                }
            }
        }
    }
    // External decoder equivalence and failing-control mutations.
    if (ok)
    {
        // Shorter encodings compare equal only when every architectural effect (including
        // EFLAGS) is preserved: addl $1 has imm8 (83) and imm32 (81) forms, and jmp has rel8/rel32.
        static const char* const asm_short_a =
            ".text\n.globl f\n.type f,@function\nf:\n  addl $1, %eax\n  jmp .L1\n.L1:\n  ret\n";
        static const char* const asm_short_b =
            ".text\n.globl f\n.type f,@function\nf:\n  .byte 0x81, 0xc0\n  .long 1\n  .byte 0xe9\n"
            "  .long 0\n  ret\n";
        // XOR writes EFLAGS while MOV $0 preserves them; a later JE observes the difference.
        static const char* const asm_zero_xor =
            ".text\n.globl f\n.type f,@function\nf:\n  cmpl $0, %edi\n  xorl %eax, %eax\n  je .L1\n"
            "  movl $1, %eax\n.L1:\n  ret\n";
        static const char* const asm_zero_mov =
            ".text\n.globl f\n.type f,@function\nf:\n  cmpl $0, %edi\n  movl $0, %eax\n  je .L1\n"
            "  movl $1, %eax\n.L1:\n  ret\n";
        // The short/long addl before leaq shifts the relocation byte offset (6 vs 9) while keeping
        // it on the same semantic instruction ordinal.
        static const char* const asm_rel_a =
            ".text\n.globl f\n.type f,@function\nf:\n  addl $1, %eax\n  leaq sym(%rip), %rax\n  ret\n";
        static const char* const asm_rel_b =
            ".text\n.globl f\n.type f,@function\nf:\n  .byte 0x81, 0xc0\n  .long 1\n"
            "  leaq sym(%rip), %rax\n  ret\n";
        static const char* const asm_rel_off =
            ".text\n.globl f\n.type f,@function\nf:\n  addl $1, %eax\n  leaq sym+4(%rip), %rax\n  ret\n";
        static const char* const asm_pad_a =
            ".text\n.globl f\n.type f,@function\nf:\n  movl $1, %eax\n  ret\n";
        static const char* const asm_pad_b =
            ".text\n.globl f\n.type f,@function\nf:\n  movl $1, %eax\n  .fill 9,1,0x90\n  ret\n";
        static const char* const asm_branch_a =
            ".text\n.globl f\n.type f,@function\nf:\n  cmpl $0, %eax\n  je .L2\n  movl $1, %eax\n.L2:\n  ret\n";
        static const char* const asm_branch_b =
            ".text\n.globl f\n.type f,@function\nf:\n  cmpl $0, %eax\n  je .L2\n.L2:\n  ret\n";
        if (!wf_ct_test_object_pair(work, clang_bin, objdump_bin, readobj_bin, "eq_short", asm_short_a, asm_short_b,
                                    true, err, err_cap) ||
            !wf_ct_test_object_pair(work, clang_bin, objdump_bin, readobj_bin, "bad_zero_flags", asm_zero_xor,
                                    asm_zero_mov, false, err, err_cap) ||
            !wf_ct_test_object_pair(work, clang_bin, objdump_bin, readobj_bin, "eq_reloc", asm_rel_a, asm_rel_b, true,
                                    err, err_cap) ||
            !wf_ct_test_object_pair(work, clang_bin, objdump_bin, readobj_bin, "bad_reloc", asm_rel_a, asm_rel_off,
                                    false, err, err_cap) ||
            !wf_ct_test_object_pair(work, clang_bin, objdump_bin, readobj_bin, "eq_pad", asm_pad_a, asm_pad_b, true,
                                    err, err_cap) ||
            !wf_ct_test_object_pair(work, clang_bin, objdump_bin, readobj_bin, "bad_branch", asm_branch_a, asm_branch_b,
                                    false, err, err_cap))
        {
            ok = false;
        }
    }
    if (ok)
    {
        char objpath[PATH_MAX], srcpath[PATH_MAX], log[PATH_MAX];
        snprintf(srcpath, sizeof(srcpath), "%s/mutation.s", work);
        snprintf(objpath, sizeof(objpath), "%s/mutation.o", work);
        snprintf(log, sizeof(log), "%s/mutation_build.log", work);
        char* const av[] = { (char*)clang_bin, "-c", "-x", "assembler", srcpath, "-o", objpath, NULL };
        if (!wf_ct_write_text(srcpath, ".text\n.globl f\n.type f,@function\nf:\n  pushq %rbp\n  movq %rsp, %rbp\n  ret\n") ||
            !wf_ct_run(av, log, err, err_cap) ||
            !wf_ct_test_mutation(work, objpath, objdump_bin, readobj_bin, 0x53u, false, err, err_cap) ||
            !wf_ct_test_mutation(work, objpath, objdump_bin, readobj_bin, 0x06u, true, err, err_cap))
        {
            ok = false;
        }
    }
    if (ok && !quiet)
    {
        printf("[self-test] PASS: SHA-256/CRC32C, WFO0/WFMOP1 codecs and corruption controls, "
               "imm8/imm32 and rel8/rel32 equivalence, xor/mov flag-semantics rejection, "
               "relocation-offset independence, padding, wrong-target/wrong-addend "
               "and byte-mutation controls\n");
    }
    return ok;
}

// ---------------------------------------------------------------------------
// Part 2 command and CLI
// ---------------------------------------------------------------------------

static bool wf_ct_verify_part2(const char* kind, const char* path, bool quiet, char* err, size_t err_cap)
{
    bool ok = false;
    const WfCtPart2Expect* expect = NULL;
    for (size_t i = 0u; i < sizeof(wf_ct_part2_expect) / sizeof(wf_ct_part2_expect[0]); i += 1u)
    {
        if (strcmp(kind, wf_ct_part2_expect[i].kind) == 0)
        {
            expect = &wf_ct_part2_expect[i];
        }
    }
    if (expect == NULL)
    {
        snprintf(err, err_cap, "unknown corpus kind '%s'", kind);
    }
    else
    {
        char sha[65];
        if (!wf_corpus_sha256_file(path, sha) || strcmp(sha, expect->sha256) != 0)
        {
            snprintf(err, err_cap, "WFMOP1 %s SHA-256 mismatch (got %s, want %s)", kind, sha, expect->sha256);
        }
        else
        {
            WfCtWfmopStats stats;
            char verr[512];
            if (!wf_ct_verify_wfmop(path, expect, &stats, verr, sizeof(verr)))
            {
                snprintf(err, err_cap, "WFMOP1 %s validation failed: %s", kind, verr);
            }
            else
            {
                if (!quiet)
                {
                    printf("[part2] PASS: %s funcs=%u syms=%u blocks=%u pmops=%u edge_mops=%u branches=%u "
                           "backward=%u rel8_candidates=%u max_branch_pmops=%llu sha256=%s\n",
                           kind, stats.funcs, stats.syms, stats.blocks, stats.pmops, stats.edge_mops, stats.branches,
                           stats.backward_branches, stats.rel8_candidates,
                           (unsigned long long)stats.max_branch_pmops, sha);
                }
                ok = true;
            }
        }
    }
    return ok;
}

static bool wf_ct_compare_objects_cmd(const char* a, const char* b, const char* objdump_bin, const char* readobj_bin,
                                      const char* work, bool quiet, char* err, size_t err_cap)
{
    bool ok = false;
    WfCorpusObj oa;
    WfCorpusObj ob;
    char serr[512];
    if (!wf_corpus_build_obj(a, objdump_bin, readobj_bin, work, &oa, serr, sizeof(serr)))
    {
        snprintf(err, err_cap, "object A decode failed: %s", serr);
    }
    else if (!wf_corpus_build_obj(b, objdump_bin, readobj_bin, work, &ob, serr, sizeof(serr)))
    {
        snprintf(err, err_cap, "object B decode failed: %s", serr);
        wf_corpus_obj_free(&oa);
    }
    else if (!wf_corpus_obj_compare(&oa, &ob, serr, sizeof(serr)))
    {
        snprintf(err, err_cap, "semantic object equivalence failed: %s", serr);
        wf_corpus_obj_free(&oa);
        wf_corpus_obj_free(&ob);
    }
    else
    {
        if (!quiet)
        {
            printf("[compare] PASS: semantic equivalence across %u functions, %u instructions, %u relocations, "
                   "%u branches (bytes %llu vs %llu, sem-sha256 %s)\n",
                   oa.func_count, oa.total_insns, oa.total_relocs, oa.total_branches,
                   (unsigned long long)oa.text_bytes, (unsigned long long)ob.text_bytes, oa.digest);
        }
        ok = true;
        wf_corpus_obj_free(&oa);
        wf_corpus_obj_free(&ob);
    }
    return ok;
}

int main(int argc, char** argv)
{
    int rc = 1;
    bool arg_ok = true;
    bool quiet = false;
    const char* mode = NULL;
    const char* clang_arg = NULL;
    const char* objdump_arg = NULL;
    const char* readobj_arg = NULL;
    const char* wf_arg = NULL;
    const char* corpus_arg = NULL;
    const char* work_arg = NULL;
    const char* kind_arg = NULL;
    const char* wfmop_arg = NULL;
    const char* enc_test_arg = NULL;
    const char* file_a = NULL;
    const char* file_b = NULL;
    for (int i = 1; i < argc && arg_ok; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "--self-test") == 0 || strcmp(a, "--verify-part1") == 0 ||
            strcmp(a, "--verify-part2") == 0 || strcmp(a, "--verify-part3") == 0 ||
            strcmp(a, "--compare-objects") == 0)
        {
            if (mode != NULL)
            {
                arg_ok = false;
            }
            else
            {
                mode = a + 2;
            }
        }
        else if (strcmp(a, "--quiet") == 0)
        {
            quiet = true;
        }
        else if (strcmp(a, "--clang") == 0 && i + 1 < argc)
        {
            clang_arg = argv[++i];
        }
        else if (strcmp(a, "--llvm-objdump") == 0 && i + 1 < argc)
        {
            objdump_arg = argv[++i];
        }
        else if (strcmp(a, "--llvm-readobj") == 0 && i + 1 < argc)
        {
            readobj_arg = argv[++i];
        }
        else if (strcmp(a, "--wf") == 0 && i + 1 < argc)
        {
            wf_arg = argv[++i];
        }
        else if (strcmp(a, "--corpus") == 0 && i + 1 < argc)
        {
            corpus_arg = argv[++i];
        }
        else if (strcmp(a, "--work") == 0 && i + 1 < argc)
        {
            work_arg = argv[++i];
        }
        else if (strcmp(a, "--kind") == 0 && i + 1 < argc)
        {
            kind_arg = argv[++i];
        }
        else if (strcmp(a, "--wfmop") == 0 && i + 1 < argc)
        {
            wfmop_arg = argv[++i];
        }
        else if (strcmp(a, "--enc-wide-test") == 0 && i + 1 < argc)
        {
            enc_test_arg = argv[++i];
        }
        else if (strcmp(a, "--object-a") == 0 && i + 1 < argc)
        {
            file_a = argv[++i];
        }
        else if (strcmp(a, "--object-b") == 0 && i + 1 < argc)
        {
            file_b = argv[++i];
        }
        else
        {
            arg_ok = false;
        }
    }
    if (arg_ok && (mode == NULL || strcmp(mode, "self-test") == 0))
    {
        mode = "self-test";
    }
    if (!arg_ok || mode == NULL)
    {
        fprintf(stderr,
                "usage: wf_opt_corpus_test --self-test | --verify-part1 --wf FILE --corpus DIR | "
                "--verify-part2 --kind K --wfmop FILE | --verify-part3 --enc-wide-test FILE | "
                "--compare-objects --object-a A --object-b B [--clang PATH] [--llvm-objdump PATH] [--llvm-readobj PATH] "
                "[--work DIR] [--quiet]\n");
    }
    else
    {
        const char* const clang_bin = clang_arg != NULL ? clang_arg : "clang";
        char objdump_bin[PATH_MAX];
        char readobj_bin[PATH_MAX];
        char tmp_work[PATH_MAX];
        const char* work = work_arg;
        bool temp_created = false;
        if (work == NULL)
        {
            snprintf(tmp_work, sizeof(tmp_work), "/tmp/wf_opt_corpus_XXXXXX");
            char* const made = mkdtemp(tmp_work);
            if (made != NULL)
            {
                work = made;
                temp_created = true;
            }
        }
        else
        {
            (void)mkdir(work, 0755);
        }
        const bool needs_tools = strcmp(mode, "verify-part2") != 0;
        if (work == NULL)
        {
            fprintf(stderr, "wf_opt_corpus_test: cannot create temporary work directory\n");
        }
        else if (needs_tools && (!wf_corpus_find_tool(objdump_arg, clang_bin, "llvm-objdump", objdump_bin,
                                                     sizeof(objdump_bin)) ||
                                !wf_corpus_find_tool(readobj_arg, clang_bin, "llvm-readobj", readobj_bin,
                                                     sizeof(readobj_bin))))
        {
            fprintf(stderr, "wf_opt_corpus_test: llvm-objdump and llvm-readobj are required\n");
        }
        else
        {
            char err[1024];
            err[0] = '\0';
            bool ok = false;
            if (strcmp(mode, "self-test") == 0)
            {
                ok = wf_ct_self_test(clang_bin, objdump_bin, readobj_bin, work, quiet, err, sizeof(err));
            }
            else if (strcmp(mode, "verify-part1") == 0)
            {
                if (wf_arg != NULL && corpus_arg != NULL)
                {
                    ok = wf_ct_verify_part1(wf_arg, corpus_arg, work, objdump_bin, readobj_bin, quiet, err,
                                            sizeof(err));
                }
                else
                {
                    snprintf(err, sizeof(err), "--verify-part1 requires --wf and --corpus");
                }
            }
            else if (strcmp(mode, "verify-part2") == 0)
            {
                if (kind_arg != NULL && wfmop_arg != NULL)
                {
                    ok = wf_ct_verify_part2(kind_arg, wfmop_arg, quiet, err, sizeof(err));
                }
                else
                {
                    snprintf(err, sizeof(err), "--verify-part2 requires --kind and --wfmop");
                }
            }
            else if (strcmp(mode, "verify-part3") == 0)
            {
                if (enc_test_arg != NULL)
                {
                    ok = wf_ct_verify_part3(enc_test_arg, clang_bin, objdump_bin, readobj_bin, work, quiet, err,
                                            sizeof(err));
                }
                else
                {
                    snprintf(err, sizeof(err), "--verify-part3 requires --enc-wide-test");
                }
            }
            else if (strcmp(mode, "compare-objects") == 0)
            {
                if (file_a != NULL && file_b != NULL)
                {
                    ok = wf_ct_compare_objects_cmd(file_a, file_b, objdump_bin, readobj_bin, work, quiet, err,
                                                   sizeof(err));
                }
                else
                {
                    snprintf(err, sizeof(err), "--compare-objects requires --object-a and --object-b");
                }
            }
            if (ok)
            {
                rc = 0;
            }
            else
            {
                fprintf(stderr, "wf_opt_corpus_test: FAIL: %s\n", err[0] != '\0' ? err : "verification failed");
            }
        }
        if (temp_created)
        {
            wf_ct_cleanup_dir(work);
        }
    }
    return rc;
}
