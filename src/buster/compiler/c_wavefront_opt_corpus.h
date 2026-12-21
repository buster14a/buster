// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path frozen replayable corpus container (#5520, #5525 Opt-10.1):
//   - WFO0 + MOP1: deterministic frozen -O0 scalar baseline mop stream captured from sqlite3.c,
//     carrying the real 8 B WfMop sequence, the object's symbol table with resolved names, and
//     its .text relocation records. Standalone and byte-size neutral to -O0 buster-wf-cc.
//   - WFMOP1 and WFEVEX1 inputs are reused from #5523 / #5650 without a second copy of their codecs.
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <buster/base.h>

#define BUSTER_WF_CORPUS_O0_MAGIC0 UINT32_C(0x304F4657) // "WFO0"
#define BUSTER_WF_CORPUS_O0_MAGIC1 UINT32_C(0x31504F4D) // "MOP1"
#define BUSTER_WF_CORPUS_O0_VERSION 1u

typedef struct WfCorpusO0Hdr WfCorpusO0Hdr;
struct WfCorpusO0Hdr
{
    uint32_t magic0;
    uint32_t magic1;
    uint32_t version;
    uint32_t crc32c;
    uint32_t mop_count;
    uint32_t sym_count;
    uint32_t str_bytes;
    uint32_t reloc_count;
    uint32_t text_bytes;
    uint32_t reserved;
};
_Static_assert(sizeof(WfCorpusO0Hdr) == 40u, "WfCorpusO0Hdr must be 40 bytes");

typedef struct WfCorpusO0Sym WfCorpusO0Sym;
struct WfCorpusO0Sym
{
    uint32_t name_off;
    uint32_t name_len;
    uint32_t shndx;
    uint32_t bind;
    uint32_t type;
    uint32_t value;
    uint32_t size;
    uint32_t reserved;
};
_Static_assert(sizeof(WfCorpusO0Sym) == 32u, "WfCorpusO0Sym must be 32 bytes");

typedef struct WfCorpusO0Reloc WfCorpusO0Reloc;
struct WfCorpusO0Reloc
{
    uint32_t offset;
    uint32_t sym_idx;
    uint32_t type;
    int32_t addend;
};
_Static_assert(sizeof(WfCorpusO0Reloc) == 16u, "WfCorpusO0Reloc must be 16 bytes");

static inline uint32_t wf_corpus_crc32c(const uint8_t* data, size_t len)
{
    uint32_t table[16];
    for (uint32_t i = 0u; i < 16u; i += 1u)
    {
        uint32_t c = i;
        for (uint32_t b = 0u; b < 4u; b += 1u)
        {
            c = (c >> 1) ^ (UINT32_C(0x82F63B78) & (UINT32_C(0) - (c & 1u)));
        }
        table[i] = c;
    }
    uint32_t crc = UINT32_C(0xFFFFFFFF);
    for (size_t i = 0u; i < len; i += 1u)
    {
        crc ^= data[i];
        crc = (crc >> 4) ^ table[crc & 15u];
        crc = (crc >> 4) ^ table[crc & 15u];
    }
    return ~crc;
}

static inline bool wf_corpus_o0_write(const char* path, const uint64_t* mops, uint32_t mop_count,
                                      const WfCorpusO0Sym* syms, uint32_t sym_count, const uint8_t* str_bytes,
                                      uint32_t str_len, const WfCorpusO0Reloc* relocs, uint32_t reloc_count,
                                      uint32_t text_bytes)
{
    bool ok = false;
    const uint64_t sym_bytes = (uint64_t)sym_count * sizeof(WfCorpusO0Sym);
    const uint64_t rel_bytes = (uint64_t)reloc_count * sizeof(WfCorpusO0Reloc);
    const uint64_t mop_bytes = (uint64_t)mop_count * sizeof(uint64_t);
    const uint64_t payload_bytes = sym_bytes + str_len + rel_bytes + mop_bytes;
    if (path != NULL && payload_bytes <= (uint64_t)SIZE_MAX &&
        (mop_count == 0u || mops != NULL) && (sym_count == 0u || syms != NULL) &&
        (str_len == 0u || str_bytes != NULL) && (reloc_count == 0u || relocs != NULL))
    {
        uint8_t* const payload = (uint8_t*)malloc(payload_bytes == 0u ? 1u : (size_t)payload_bytes);
        if (payload != NULL)
        {
            uint64_t at = 0u;
            if (sym_bytes != 0u)
            {
                memcpy(payload + at, syms, (size_t)sym_bytes);
                at += sym_bytes;
            }
            if (str_len != 0u)
            {
                memcpy(payload + at, str_bytes, str_len);
                at += str_len;
            }
            if (rel_bytes != 0u)
            {
                memcpy(payload + at, relocs, (size_t)rel_bytes);
                at += rel_bytes;
            }
            if (mop_bytes != 0u)
            {
                memcpy(payload + at, mops, (size_t)mop_bytes);
            }
            WfCorpusO0Hdr hdr;
            memset(&hdr, 0, sizeof(hdr));
            hdr.magic0 = BUSTER_WF_CORPUS_O0_MAGIC0;
            hdr.magic1 = BUSTER_WF_CORPUS_O0_MAGIC1;
            hdr.version = BUSTER_WF_CORPUS_O0_VERSION;
            hdr.crc32c = wf_corpus_crc32c(payload, (size_t)payload_bytes);
            hdr.mop_count = mop_count;
            hdr.sym_count = sym_count;
            hdr.str_bytes = str_len;
            hdr.reloc_count = reloc_count;
            hdr.text_bytes = text_bytes;
            FILE* const fp = fopen(path, "wb");
            if (fp != NULL)
            {
                const bool hdr_ok = fwrite(&hdr, 1u, sizeof(hdr), fp) == sizeof(hdr);
                const bool pay_ok = !hdr_ok || fwrite(payload, 1u, (size_t)payload_bytes, fp) == (size_t)payload_bytes;
                const bool flush_ok = ferror(fp) == 0;
                const int close_rc = fclose(fp);
                ok = hdr_ok && pay_ok && flush_ok && close_rc == 0;
            }
            free(payload);
        }
    }
    return ok;
}

static inline uint8_t* wf_corpus_read_file(const char* path, size_t* out_len)
{
    uint8_t* data = NULL;
    *out_len = 0u;
    FILE* const fp = fopen(path, "rb");
    if (fp != NULL)
    {
        if (fseek(fp, 0, SEEK_END) == 0)
        {
            const long sz = ftell(fp);
            if (sz >= 0 && fseek(fp, 0, SEEK_SET) == 0)
            {
                const size_t len = (size_t)sz;
                uint8_t* const buf = (uint8_t*)malloc(len == 0u ? 1u : len);
                if (buf != NULL)
                {
                    if (len == 0u || fread(buf, 1u, len, fp) == len)
                    {
                        data = buf;
                        *out_len = len;
                    }
                    else
                    {
                        free(buf);
                    }
                }
            }
        }
        fclose(fp);
    }
    return data;
}

static inline bool wf_corpus_o0_read(const char* path, WfCorpusO0Hdr* out_hdr, WfCorpusO0Sym** out_syms,
                                     uint8_t** out_str, WfCorpusO0Reloc** out_relocs, uint64_t** out_mops)
{
    bool ok = false;
    size_t raw_len = 0u;
    uint8_t* const raw = wf_corpus_read_file(path, &raw_len);
    if (raw != NULL && raw_len >= sizeof(WfCorpusO0Hdr))
    {
        WfCorpusO0Hdr hdr;
        memcpy(&hdr, raw, sizeof(hdr));
        const uint64_t sym_bytes = (uint64_t)hdr.sym_count * sizeof(WfCorpusO0Sym);
        const uint64_t rel_bytes = (uint64_t)hdr.reloc_count * sizeof(WfCorpusO0Reloc);
        const uint64_t mop_bytes = (uint64_t)hdr.mop_count * sizeof(uint64_t);
        const uint64_t payload_bytes = sym_bytes + (uint64_t)hdr.str_bytes + rel_bytes + mop_bytes;
        if (hdr.magic0 == BUSTER_WF_CORPUS_O0_MAGIC0 && hdr.magic1 == BUSTER_WF_CORPUS_O0_MAGIC1 &&
            hdr.version == BUSTER_WF_CORPUS_O0_VERSION && hdr.reserved == 0u &&
            payload_bytes == (uint64_t)(raw_len - sizeof(hdr)) &&
            hdr.crc32c == wf_corpus_crc32c(raw + sizeof(hdr), (size_t)payload_bytes))
        {
            WfCorpusO0Sym* const syms = (WfCorpusO0Sym*)malloc(sym_bytes == 0u ? 1u : (size_t)sym_bytes);
            uint8_t* const str = (uint8_t*)malloc(hdr.str_bytes == 0u ? 1u : hdr.str_bytes);
            WfCorpusO0Reloc* const relocs = (WfCorpusO0Reloc*)malloc(rel_bytes == 0u ? 1u : (size_t)rel_bytes);
            uint64_t* const mops = (uint64_t*)malloc(mop_bytes == 0u ? 1u : (size_t)mop_bytes);
            if (syms != NULL && str != NULL && relocs != NULL && mops != NULL)
            {
                const uint8_t* const payload = raw + sizeof(hdr);
                uint64_t at = 0u;
                if (sym_bytes != 0u)
                {
                    memcpy(syms, payload + at, (size_t)sym_bytes);
                    at += sym_bytes;
                }
                if (hdr.str_bytes != 0u)
                {
                    memcpy(str, payload + at, hdr.str_bytes);
                    at += hdr.str_bytes;
                }
                if (rel_bytes != 0u)
                {
                    memcpy(relocs, payload + at, (size_t)rel_bytes);
                    at += rel_bytes;
                }
                if (mop_bytes != 0u)
                {
                    memcpy(mops, payload + at, (size_t)mop_bytes);
                }
                bool names_ok = true;
                for (uint32_t i = 0u; i < hdr.sym_count && names_ok; i += 1u)
                {
                    names_ok = syms[i].name_off <= hdr.str_bytes &&
                               syms[i].name_len <= hdr.str_bytes - syms[i].name_off;
                }
                for (uint32_t i = 0u; i < hdr.reloc_count && names_ok; i += 1u)
                {
                    const uint32_t si = relocs[i].sym_idx;
                    names_ok = si < hdr.sym_count || ((si & UINT32_C(0x80000000)) != 0u && (si & UINT32_C(0x7fffffff)) < 16u);
                }
                if (names_ok)
                {
                    if (out_hdr != NULL)
                    {
                        *out_hdr = hdr;
                    }
                    if (out_syms != NULL)
                    {
                        *out_syms = syms;
                    }
                    if (out_str != NULL)
                    {
                        *out_str = str;
                    }
                    if (out_relocs != NULL)
                    {
                        *out_relocs = relocs;
                    }
                    if (out_mops != NULL)
                    {
                        *out_mops = mops;
                    }
                    else
                    {
                        free(mops);
                    }
                    if (out_syms == NULL)
                    {
                        free(syms);
                    }
                    if (out_str == NULL)
                    {
                        free(str);
                    }
                    if (out_relocs == NULL)
                    {
                        free(relocs);
                    }
                    ok = true;
                }
                else
                {
                    free(syms);
                    free(str);
                    free(relocs);
                    free(mops);
                }
            }
            else
            {
                free(syms);
                free(str);
                free(relocs);
                free(mops);
            }
        }
        free(raw);
    }
    return ok;
}
