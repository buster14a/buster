// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Wavefront optimizing path external-decoder corpus verification (#5520, #5525 Opt-10.1):
//   - SHA-256 of frozen corpus artifacts and normalized object semantics.
//   - Reads ELF64 ET_REL objects through llvm-objdump -d -r and llvm-readobj -r, resolves all
//     direct branch targets to semantic instruction ordinals, normalizes instruction spellings
//     so valid shorter encodings (#5239 short forms, rel8/rel32 jumps) compare equal, and
//     reports semantic differences by function/instruction.
//   - Also validates relocation entries, their attachment to instructions, and header/section
//     bounds independently of the compiler's own ELF writer.
#pragma once

#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <buster/compiler/c_wavefront_opt_corpus.h>

// ---------------------------------------------------------------------------
// 1. SHA-256
// ---------------------------------------------------------------------------

typedef struct WfCorpusSha256 WfCorpusSha256;
struct WfCorpusSha256
{
    uint32_t h[8];
    uint64_t total;
    uint8_t block[64];
    uint32_t used;
};

static const uint32_t wf_corpus_sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static inline uint32_t wf_corpus_rotr(uint32_t x, uint32_t n)
{
    return (x >> n) | (x << (32u - n));
}

static void wf_corpus_sha256_compress(WfCorpusSha256* s, const uint8_t* p)
{
    uint32_t w[64];
    for (uint32_t i = 0u; i < 16u; i += 1u)
    {
        w[i] = ((uint32_t)p[i * 4u] << 24) | ((uint32_t)p[i * 4u + 1u] << 16) | ((uint32_t)p[i * 4u + 2u] << 8) |
               (uint32_t)p[i * 4u + 3u];
    }
    for (uint32_t i = 16u; i < 64u; i += 1u)
    {
        const uint32_t s0 = wf_corpus_rotr(w[i - 15u], 7u) ^ wf_corpus_rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
        const uint32_t s1 = wf_corpus_rotr(w[i - 2u], 17u) ^ wf_corpus_rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }
    uint32_t a = s->h[0];
    uint32_t b = s->h[1];
    uint32_t c = s->h[2];
    uint32_t d = s->h[3];
    uint32_t e = s->h[4];
    uint32_t f = s->h[5];
    uint32_t g = s->h[6];
    uint32_t h = s->h[7];
    for (uint32_t i = 0u; i < 64u; i += 1u)
    {
        const uint32_t s1 = wf_corpus_rotr(e, 6u) ^ wf_corpus_rotr(e, 11u) ^ wf_corpus_rotr(e, 25u);
        const uint32_t ch = (e & f) ^ (~e & g);
        const uint32_t t1 = h + s1 + ch + wf_corpus_sha256_k[i] + w[i];
        const uint32_t s0 = wf_corpus_rotr(a, 2u) ^ wf_corpus_rotr(a, 13u) ^ wf_corpus_rotr(a, 22u);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    s->h[0] += a;
    s->h[1] += b;
    s->h[2] += c;
    s->h[3] += d;
    s->h[4] += e;
    s->h[5] += f;
    s->h[6] += g;
    s->h[7] += h;
}

static void wf_corpus_sha256_init(WfCorpusSha256* s)
{
    s->h[0] = 0x6a09e667u;
    s->h[1] = 0xbb67ae85u;
    s->h[2] = 0x3c6ef372u;
    s->h[3] = 0xa54ff53au;
    s->h[4] = 0x510e527fu;
    s->h[5] = 0x9b05688cu;
    s->h[6] = 0x1f83d9abu;
    s->h[7] = 0x5be0cd19u;
    s->total = 0u;
    s->used = 0u;
}

static void wf_corpus_sha256_update(WfCorpusSha256* s, const uint8_t* data, size_t len)
{
    s->total += (uint64_t)len;
    size_t at = 0u;
    while (at < len)
    {
        const uint32_t take = (uint32_t)((len - at) < (size_t)(64u - s->used) ? (len - at) : (size_t)(64u - s->used));
        memcpy(s->block + s->used, data + at, take);
        s->used += take;
        at += take;
        if (s->used == 64u)
        {
            wf_corpus_sha256_compress(s, s->block);
            s->used = 0u;
        }
    }
}

static void wf_corpus_sha256_final(WfCorpusSha256* s, uint8_t out[32])
{
    const uint64_t bits = s->total * 8u;
    const uint8_t one = 0x80u;
    wf_corpus_sha256_update(s, &one, 1u);
    while (s->used != 56u)
    {
        const uint8_t zero = 0u;
        wf_corpus_sha256_update(s, &zero, 1u);
    }
    uint8_t len_be[8];
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        len_be[i] = (uint8_t)(bits >> (56u - i * 8u));
    }
    s->total -= 8u;
    wf_corpus_sha256_update(s, len_be, 8u);
    for (uint32_t i = 0u; i < 8u; i += 1u)
    {
        out[i * 4u] = (uint8_t)(s->h[i] >> 24);
        out[i * 4u + 1u] = (uint8_t)(s->h[i] >> 16);
        out[i * 4u + 2u] = (uint8_t)(s->h[i] >> 8);
        out[i * 4u + 3u] = (uint8_t)s->h[i];
    }
}

static void wf_corpus_hex(const uint8_t* bytes, size_t len, char* out)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0u; i < len; i += 1u)
    {
        out[i * 2u] = hex[bytes[i] >> 4u];
        out[i * 2u + 1u] = hex[bytes[i] & 15u];
    }
    out[len * 2u] = '\0';
}

static bool wf_corpus_sha256_file(const char* path, char out_hex[65])
{
    bool ok = false;
    size_t len = 0u;
    uint8_t* const data = wf_corpus_read_file(path, &len);
    if (data != NULL)
    {
        WfCorpusSha256 sha;
        wf_corpus_sha256_init(&sha);
        wf_corpus_sha256_update(&sha, data, len);
        uint8_t digest[32];
        wf_corpus_sha256_final(&sha, digest);
        wf_corpus_hex(digest, sizeof(digest), out_hex);
        free(data);
        ok = true;
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 2. String Builder
// ---------------------------------------------------------------------------

typedef struct WfCorpusStr WfCorpusStr;
struct WfCorpusStr
{
    char* data;
    size_t len;
    size_t cap;
    bool failed;
};

static void wf_corpus_str_init(WfCorpusStr* s)
{
    s->data = NULL;
    s->len = 0u;
    s->cap = 0u;
    s->failed = false;
}

static void wf_corpus_str_free(WfCorpusStr* s)
{
    free(s->data);
    s->data = NULL;
    s->len = 0u;
    s->cap = 0u;
}

static bool wf_corpus_str_reserve(WfCorpusStr* s, size_t add)
{
    bool ok = !s->failed;
    if (ok && s->len + add + 1u > s->cap)
    {
        size_t ncap = s->cap == 0u ? 4096u : s->cap;
        while (ncap < s->len + add + 1u)
        {
            ncap *= 2u;
        }
        char* const grown = (char*)realloc(s->data, ncap);
        if (grown == NULL)
        {
            s->failed = true;
            ok = false;
        }
        else
        {
            s->data = grown;
            s->cap = ncap;
        }
    }
    return ok;
}

static void wf_corpus_str_append_n(WfCorpusStr* s, const char* text, size_t n)
{
    if (wf_corpus_str_reserve(s, n))
    {
        memcpy(s->data + s->len, text, n);
        s->len += n;
        s->data[s->len] = '\0';
    }
}

static void wf_corpus_str_append(WfCorpusStr* s, const char* text)
{
    wf_corpus_str_append_n(s, text, strlen(text));
}

static void wf_corpus_str_printf(WfCorpusStr* s, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    const int need = vsnprintf(NULL, 0u, fmt, ap);
    va_end(ap);
    if (need >= 0 && wf_corpus_str_reserve(s, (size_t)need))
    {
        (void)vsnprintf(s->data + s->len, (size_t)need + 1u, fmt, ap2);
        s->len += (size_t)need;
    }
    else
    {
        s->failed = true;
    }
    va_end(ap2);
}

// ---------------------------------------------------------------------------
// 3. Subprocess and Line Helpers
// ---------------------------------------------------------------------------

static int wf_corpus_run_cmd(char* const argv[], const char* out_path)
{
    int rc = -1;
    const pid_t pid = fork();
    if (pid == 0)
    {
        if (out_path != NULL)
        {
            const int fd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0)
            {
                (void)dup2(fd, STDOUT_FILENO);
                (void)dup2(fd, STDERR_FILENO);
                (void)close(fd);
            }
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    if (pid > 0)
    {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
        {
        }
        if (WIFEXITED(status))
        {
            rc = WEXITSTATUS(status);
        }
    }
    return rc;
}

static bool wf_corpus_find_tool(const char* explicit_path, const char* clang_bin, const char* name, char* out,
                                size_t cap)
{
    bool found = false;
    out[0] = '\0';
    if (explicit_path != NULL && explicit_path[0] != '\0')
    {
        snprintf(out, cap, "%s", explicit_path);
        found = (access(out, X_OK) == 0);
    }
    if (!found && clang_bin != NULL && clang_bin[0] != '\0')
    {
        const char* const slash = strrchr(clang_bin, '/');
        if (slash != NULL)
        {
            const size_t dir_len = (size_t)(slash - clang_bin);
            if (dir_len + 1u + strlen(name) + 1u <= cap)
            {
                snprintf(out, cap, "%.*s/%s", (int)dir_len, clang_bin, name);
                found = (access(out, X_OK) == 0);
            }
        }
    }
    if (!found)
    {
        const char* const path_env = getenv("PATH");
        const char* p = path_env;
        while (p != NULL && *p != '\0' && !found)
        {
            const char* const colon = strchr(p, ':');
            const size_t dlen = colon != NULL ? (size_t)(colon - p) : strlen(p);
            if (dlen != 0u && dlen + 1u + strlen(name) + 1u <= cap)
            {
                snprintf(out, cap, "%.*s/%s", (int)dlen, p, name);
                found = (access(out, X_OK) == 0);
            }
            p = colon != NULL ? colon + 1 : NULL;
        }
    }
    if (!found)
    {
        out[0] = '\0';
    }
    return found;
}

static void wf_corpus_trim_inplace(char* s)
{
    const size_t len = strlen(s);
    size_t start = 0u;
    while (start < len && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n'))
    {
        start += 1u;
    }
    size_t end = len;
    while (end > start && (s[end - 1u] == ' ' || s[end - 1u] == '\t' || s[end - 1u] == '\r' || s[end - 1u] == '\n'))
    {
        end -= 1u;
    }
    if (start != 0u)
    {
        memmove(s, s + start, end - start);
    }
    s[end - start] = '\0';
}

static bool wf_corpus_parse_u64_hex_prefix(const char* text, uint64_t* out, const char** end)
{
    bool ok = false;
    uint64_t v = 0u;
    const char* p = text;
    while (*p == ' ' || *p == '\t')
    {
        p += 1;
    }
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
    {
        p += 2;
        const char* const digits = p;
        while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'))
        {
            const uint32_t d = (*p >= '0' && *p <= '9') ? (uint32_t)(*p - '0')
                               : (*p >= 'a' && *p <= 'f') ? (uint32_t)(*p - 'a' + 10)
                                                         : (uint32_t)(*p - 'A' + 10);
            v = (v << 4) | d;
            p += 1;
        }
        ok = p != digits;
    }
    if (ok)
    {
        *out = v;
        if (end != NULL)
        {
            *end = p;
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 4. Minimal ELF64 Symbol and Section Reader
// ---------------------------------------------------------------------------

static int wf_corpus_cmp_func_by_addr(const void* a, const void* b);

typedef struct WfCorpusElfSym WfCorpusElfSym;
struct WfCorpusElfSym
{
    char name[256];
    uint64_t value;
    uint64_t size;
    uint16_t shndx;
    uint8_t type;
    uint8_t bind;
};

typedef struct WfCorpusElfInfo WfCorpusElfInfo;
struct WfCorpusElfInfo
{
    uint64_t text_addr;
    uint64_t text_offset;
    uint64_t text_size;
    uint64_t rela_text_entries;
    uint8_t* text_data;
    WfCorpusElfSym* funcs;
    uint32_t func_count;
};

static bool wf_corpus_elf_parse(const char* path, WfCorpusElfInfo* info)
{
    bool ok = false;
    memset(info, 0, sizeof(*info));
    size_t len = 0u;
    uint8_t* const raw = wf_corpus_read_file(path, &len);
    if (raw != NULL && len >= sizeof(Elf64_Ehdr))
    {
        Elf64_Ehdr eh;
        memcpy(&eh, raw, sizeof(eh));
        if (memcmp(eh.e_ident, ELFMAG, SELFMAG) == 0 && eh.e_ident[EI_CLASS] == ELFCLASS64 &&
            eh.e_machine == EM_X86_64 && eh.e_shentsize == sizeof(Elf64_Shdr))
        {
            const uint64_t sh_bytes = (uint64_t)eh.e_shnum * sizeof(Elf64_Shdr);
            if (eh.e_shoff <= len && sh_bytes <= len - eh.e_shoff && eh.e_shstrndx < eh.e_shnum)
            {
                const Elf64_Shdr* const shs = (const Elf64_Shdr*)(const void*)(raw + eh.e_shoff);
                const Elf64_Shdr* const shstr = &shs[eh.e_shstrndx];
                if (shstr->sh_offset <= len && shstr->sh_size <= len - shstr->sh_offset)
                {
                    const char* const names = (const char*)(raw + shstr->sh_offset);
                    const uint32_t names_len = (uint32_t)shstr->sh_size;
                    uint32_t text_idx = UINT32_MAX;
                    uint32_t symtab_idx = UINT32_MAX;
                    uint32_t strtab_idx = UINT32_MAX;
                    bool rela_text = false;
                    for (uint32_t i = 0u; i < eh.e_shnum; i += 1u)
                    {
                        const Elf64_Shdr* const sh = &shs[i];
                        if (sh->sh_name < names_len)
                        {
                            const char* const nm = names + sh->sh_name;
                            if (strcmp(nm, ".text") == 0)
                            {
                                text_idx = i;
                            }
                            else if (strcmp(nm, ".symtab") == 0)
                            {
                                symtab_idx = i;
                            }
                            else if (strcmp(nm, ".strtab") == 0)
                            {
                                strtab_idx = i;
                            }
                            else if (strcmp(nm, ".rela.text") == 0)
                            {
                                rela_text = true;
                                info->rela_text_entries = sh->sh_size / sizeof(Elf64_Rela);
                            }
                        }
                    }
                    if (text_idx != UINT32_MAX && symtab_idx != UINT32_MAX && strtab_idx != UINT32_MAX)
                    {
                        const Elf64_Shdr* const tsh = &shs[text_idx];
                        const Elf64_Shdr* const sysh = &shs[symtab_idx];
                        const Elf64_Shdr* const stsh = &shs[strtab_idx];
                        if (tsh->sh_offset <= len && tsh->sh_size <= len - tsh->sh_offset && sysh->sh_offset <= len &&
                            sysh->sh_size <= len - sysh->sh_offset && stsh->sh_offset <= len &&
                            stsh->sh_size <= len - stsh->sh_offset)
                        {
                            info->text_addr = tsh->sh_addr;
                            info->text_offset = tsh->sh_offset;
                            info->text_size = tsh->sh_size;
                            info->text_data = (uint8_t*)malloc(tsh->sh_size == 0u ? 1u : (size_t)tsh->sh_size);
                            if (info->text_data != NULL && tsh->sh_size != 0u)
                            {
                                memcpy(info->text_data, raw + tsh->sh_offset, (size_t)tsh->sh_size);
                            }
                            const uint32_t sym_count = (uint32_t)(sysh->sh_size / sizeof(Elf64_Sym));
                            const Elf64_Sym* const syms = (const Elf64_Sym*)(const void*)(raw + sysh->sh_offset);
                            const char* const strs = (const char*)(raw + stsh->sh_offset);
                            const uint32_t strs_len = (uint32_t)stsh->sh_size;
                            WfCorpusElfSym* const funcs = (WfCorpusElfSym*)calloc(sym_count == 0u ? 1u : sym_count, sizeof(WfCorpusElfSym));
                            if (funcs != NULL)
                            {
                                uint32_t fcnt = 0u;
                                for (uint32_t i = 0u; i < sym_count; i += 1u)
                                {
                                    const Elf64_Sym* const sym = &syms[i];
                                    const uint8_t type = ELF64_ST_TYPE(sym->st_info);
                                    if (type == STT_FUNC && sym->st_shndx == text_idx && sym->st_name < strs_len &&
                                        sym->st_value >= tsh->sh_addr &&
                                        sym->st_value < tsh->sh_addr + tsh->sh_size)
                                    {
                                        WfCorpusElfSym* const f = &funcs[fcnt];
                                        snprintf(f->name, sizeof(f->name), "%s", strs + sym->st_name);
                                        f->value = sym->st_value;
                                        f->size = sym->st_size;
                                        f->shndx = sym->st_shndx;
                                        f->type = type;
                                        f->bind = ELF64_ST_BIND(sym->st_info);
                                        fcnt += 1u;
                                    }
                                }
                                qsort(funcs, fcnt, sizeof(WfCorpusElfSym), wf_corpus_cmp_func_by_addr);
                                for (uint32_t i = 0u; i < fcnt; i += 1u)
                                {
                                    if (funcs[i].size == 0u)
                                    {
                                        const uint64_t lim = i + 1u < fcnt ? funcs[i + 1u].value
                                                                           : tsh->sh_addr + tsh->sh_size;
                                        funcs[i].size = lim > funcs[i].value ? lim - funcs[i].value : 0u;
                                    }
                                }
                                info->funcs = funcs;
                                info->func_count = fcnt;
                                ok = info->text_data != NULL && (rela_text || info->rela_text_entries == 0u);
                            }
                        }
                    }
                }
            }
        }
        free(raw);
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 5. Object Semantic Model and External Decoder Pipeline
// ---------------------------------------------------------------------------

typedef struct WfCorpusRel WfCorpusRel;
struct WfCorpusRel
{
    uint64_t offset;
    char type[40];
    char symbol[256];
    int64_t addend;
    uint32_t instr_idx;
};

typedef struct WfCorpusIns WfCorpusIns;
struct WfCorpusIns
{
    uint64_t addr;
    uint32_t size;
    char mnemonic[48];
    char operands[256];
    bool is_nop;
    bool is_branch;
    uint32_t rel_first;
    uint32_t rel_count;
    uint32_t sem_idx;
    char canon[384];
};

typedef struct WfCorpusObjFunc WfCorpusObjFunc;
struct WfCorpusObjFunc
{
    char name[256];
    char* canon;
    uint32_t canon_lines;
    uint32_t insn_count;
    uint32_t reloc_count;
    uint64_t bytes;
};

typedef struct WfCorpusObj WfCorpusObj;
struct WfCorpusObj
{
    WfCorpusObjFunc* funcs;
    uint32_t func_count;
    uint32_t total_insns;
    uint32_t total_nops;
    uint32_t total_relocs;
    uint32_t total_branches;
    uint64_t text_bytes;
    char digest[65];
};

typedef struct WfCorpusTable WfCorpusTable;
struct WfCorpusTable
{
    uint64_t start;
    uint64_t end;
    uint32_t entries;
    uint64_t dispatch_addr;
};

typedef struct WfCorpusObjBuild WfCorpusObjBuild;
struct WfCorpusObjBuild
{
    WfCorpusElfInfo elf;
    WfCorpusIns* insns;
    uint32_t insn_count;
    uint32_t insn_cap;
    WfCorpusRel* rels;
    uint32_t rel_count;
    uint32_t rel_cap;
    uint64_t* objdump_rel_offsets;
    char (*objdump_rel_types)[40];
    uint32_t objdump_rel_count;
    uint32_t objdump_rel_cap;
    WfCorpusTable* tables;
    uint32_t table_count;
    uint32_t table_cap;
};

static void wf_corpus_obj_build_free(WfCorpusObjBuild* b)
{
    free(b->elf.funcs);
    free(b->elf.text_data);
    free(b->tables);
    free(b->insns);
    free(b->rels);
    free(b->objdump_rel_offsets);
    free(b->objdump_rel_types);
    memset(b, 0, sizeof(*b));
}

static bool wf_corpus_add_insn(WfCorpusObjBuild* b, uint64_t addr, uint32_t size, const char* mnemonic,
                               const char* operands)
{
    bool ok = false;
    if (b->insn_count == b->insn_cap)
    {
        const uint32_t ncap = b->insn_cap == 0u ? 4096u : b->insn_cap * 2u;
        WfCorpusIns* const grown = (WfCorpusIns*)realloc(b->insns, (size_t)ncap * sizeof(WfCorpusIns));
        if (grown != NULL)
        {
            b->insns = grown;
            b->insn_cap = ncap;
        }
    }
    if (b->insn_count < b->insn_cap)
    {
        WfCorpusIns* const in = &b->insns[b->insn_count++];
        memset(in, 0, sizeof(*in));
        in->addr = addr;
        in->size = size;
        snprintf(in->mnemonic, sizeof(in->mnemonic), "%s", mnemonic);
        snprintf(in->operands, sizeof(in->operands), "%s", operands);
        in->rel_first = UINT32_MAX;
        in->sem_idx = UINT32_MAX;
        ok = true;
    }
    return ok;
}

static bool wf_corpus_add_reloc(WfCorpusObjBuild* b, uint64_t offset, const char* type, const char* symbol, int64_t addend)
{
    bool ok = false;
    if (b->rel_count == b->rel_cap)
    {
        const uint32_t ncap = b->rel_cap == 0u ? 256u : b->rel_cap * 2u;
        WfCorpusRel* const grown = (WfCorpusRel*)realloc(b->rels, (size_t)ncap * sizeof(WfCorpusRel));
        if (grown != NULL)
        {
            b->rels = grown;
            b->rel_cap = ncap;
        }
    }
    if (b->rel_count < b->rel_cap)
    {
        WfCorpusRel* const r = &b->rels[b->rel_count++];
        memset(r, 0, sizeof(*r));
        r->offset = offset;
        snprintf(r->type, sizeof(r->type), "%s", type);
        snprintf(r->symbol, sizeof(r->symbol), "%s", symbol);
        r->addend = addend;
        r->instr_idx = UINT32_MAX;
        ok = true;
    }
    return ok;
}

static bool wf_corpus_objdump_rel_add(WfCorpusObjBuild* b, uint64_t offset, const char* type)
{
    bool ok = false;
    if (b->objdump_rel_count == b->objdump_rel_cap)
    {
        const uint32_t ncap = b->objdump_rel_cap == 0u ? 256u : b->objdump_rel_cap * 2u;
        uint64_t* const noff = (uint64_t*)realloc(b->objdump_rel_offsets, (size_t)ncap * sizeof(uint64_t));
        char(*ntype)[40] = (char(*)[40])realloc(b->objdump_rel_types, (size_t)ncap * 40u);
        if (noff != NULL)
        {
            b->objdump_rel_offsets = noff;
        }
        if (ntype != NULL)
        {
            b->objdump_rel_types = ntype;
        }
        if (noff == NULL || ntype == NULL)
        {
            if (noff != NULL)
            {
                b->objdump_rel_offsets = NULL;
            }
            if (ntype != NULL)
            {
                b->objdump_rel_types = NULL;
            }
        }
        else
        {
            b->objdump_rel_cap = ncap;
        }
    }
    if (b->objdump_rel_count < b->objdump_rel_cap)
    {
        b->objdump_rel_offsets[b->objdump_rel_count] = offset;
        snprintf(b->objdump_rel_types[b->objdump_rel_count], 40u, "%s", type);
        b->objdump_rel_count += 1u;
        ok = true;
    }
    return ok;
}

static bool wf_corpus_parse_objdump_text(const char* path, WfCorpusObjBuild* b)
{
    bool ok = true;
    char section[128] = "";
    FILE* const fp = fopen(path, "r");
    if (fp == NULL)
    {
        ok = false;
    }
    else
    {
        char line[1024];
        while (ok && fgets(line, sizeof(line), fp) != NULL)
        {
            char work[1024];
            snprintf(work, sizeof(work), "%s", line);
            wf_corpus_trim_inplace(work);
            if (work[0] == '\0')
            {
                continue;
            }
            if (strncmp(work, "Disassembly of section ", 23u) == 0)
            {
                const char* const sv = work + 23u;
                const size_t sl = strlen(sv);
                if (sl > 0u && sv[sl - 1u] == ':')
                {
                    const size_t n = sl - 1u < sizeof(section) - 1u ? sl - 1u : sizeof(section) - 1u;
                    memcpy(section, sv, n);
                    section[n] = '\0';
                }
            }
            else if (strcmp(section, ".text") == 0)
            {
                const char* const colon = strchr(work, ':');
                if (colon != NULL)
                {
                    char addr_text[64];
                    const size_t alen = (size_t)(colon - work);
                    if (alen < sizeof(addr_text))
                    {
                        memcpy(addr_text, work, alen);
                        addr_text[alen] = '\0';
                        uint64_t addr = 0u;
                        uint64_t parsed = 0u;
                        bool hex_ok = true;
                        for (size_t di = 0u; di < alen; di += 1u)
                        {
                            const char c = addr_text[di];
                            const uint32_t d = (c >= '0' && c <= '9') ? (uint32_t)(c - '0')
                                                : (c >= 'a' && c <= 'f') ? (uint32_t)(c - 'a' + 10)
                                                : (c >= 'A' && c <= 'F') ? (uint32_t)(c - 'A' + 10)
                                                                         : 99u;
                            if (d > 15u)
                            {
                                hex_ok = false;
                            }
                            else
                            {
                                parsed = (parsed << 4) | d;
                            }
                        }
                        if (hex_ok && alen > 0u)
                        {
                            addr = parsed;
                            const char* rest = colon + 1;
                            while (*rest == ' ' || *rest == '\t')
                            {
                                rest += 1;
                            }
                            const char* const rp = strstr(rest, "R_X86_64_");
                            if (rp != NULL)
                            {
                                char rtype[40];
                                size_t ti = 0u;
                                const char* q = rp;
                                while (*q != '\0' && *q != ' ' && *q != '\t' && ti + 1u < sizeof(rtype))
                                {
                                    rtype[ti++] = *q++;
                                }
                                rtype[ti] = '\0';
                                ok = ok && wf_corpus_objdump_rel_add(b, addr, rtype);
                            }
                            else if (rest[0] != '\0')
                            {
                                const char* const tab = strchr(rest, '\t');
                                uint32_t raw_size = 0u;
                                const char* mnem_src = rest;
                                if (tab != NULL)
                                {
                                    const char* p = rest;
                                    while (p < tab)
                                    {
                                        while (p < tab && (*p == ' ' || *p == '\t'))
                                        {
                                            p += 1;
                                        }
                                        const char* const tok = p;
                                        while (p < tab && *p != ' ' && *p != '\t')
                                        {
                                            p += 1;
                                        }
                                        if (p - tok == 2u)
                                        {
                                            raw_size += 1u;
                                        }
                                        else if (p - tok != 0u)
                                        {
                                            raw_size = 0u;
                                            break;
                                        }
                                    }
                                    mnem_src = tab + 1;
                                    while (*mnem_src == ' ' || *mnem_src == '\t')
                                    {
                                        mnem_src += 1;
                                    }
                                }
                                char mnem[48];
                                char ops[256];
                                ops[0] = '\0';
                                const char* const sp = strpbrk(mnem_src, " \t");
                                if (sp == NULL)
                                {
                                    snprintf(mnem, sizeof(mnem), "%s", mnem_src);
                                }
                                else
                                {
                                    const size_t ml = (size_t)(sp - mnem_src);
                                    snprintf(mnem, sizeof(mnem), "%.*s", (int)ml, mnem_src);
                                    const char* op = sp;
                                    while (*op == ' ' || *op == '\t')
                                    {
                                        op += 1;
                                    }
                                    snprintf(ops, sizeof(ops), "%s", op);
                                }
                                char* const hash = strchr(ops, '#');
                                if (hash != NULL)
                                {
                                    *hash = '\0';
                                }
                                wf_corpus_trim_inplace(mnem);
                                wf_corpus_trim_inplace(ops);
                                if (mnem[0] != '\0' && raw_size != 0u)
                                {
                                    ok = ok && wf_corpus_add_insn(b, addr, raw_size, mnem, ops);
                                }
                            }
                        }
                    }
                }
            }
        }
        fclose(fp);
    }
    return ok;
}

static bool wf_corpus_parse_readobj_relocs(const char* path, WfCorpusObjBuild* b)
{
    bool ok = true;
    char section[128] = "";
    FILE* const fp = fopen(path, "r");
    if (fp == NULL)
    {
        ok = false;
    }
    else
    {
        char line[1024];
        while (ok && fgets(line, sizeof(line), fp) != NULL)
        {
            char work[1024];
            snprintf(work, sizeof(work), "%s", line);
            wf_corpus_trim_inplace(work);
            if (strncmp(work, "Section (", 9u) == 0)
            {
                const char* const dot = strchr(work, '.');
                if (dot != NULL)
                {
                    size_t si = 0u;
                    while (dot[si] != '\0' && dot[si] != ' ' && dot[si] != '{' && si + 1u < sizeof(section))
                    {
                        section[si] = dot[si];
                        si += 1u;
                    }
                    section[si] = '\0';
                }
            }
            else if (strcmp(work, "}") == 0)
            {
                section[0] = '\0';
            }
            else if (strcmp(section, ".rela.text") == 0 && strncmp(work, "0x", 2u) == 0)
            {
                uint64_t offset = 0u;
                const char* p = work;
                const bool off_ok = wf_corpus_parse_u64_hex_prefix(p, &offset, &p);
                while (*p == ' ' || *p == '\t')
                {
                    p += 1;
                }
                char type[40];
                size_t ti = 0u;
                while (p[ti] != '\0' && p[ti] != ' ' && p[ti] != '\t' && ti + 1u < sizeof(type))
                {
                    type[ti] = p[ti];
                    ti += 1u;
                }
                type[ti] = '\0';
                const char* q = p + ti;
                while (*q == ' ' || *q == '\t')
                {
                    q += 1;
                }
                char sym[256];
                size_t si = 0u;
                while (q[si] != '\0' && q[si] != ' ' && q[si] != '\t' && si + 1u < sizeof(sym))
                {
                    sym[si] = q[si];
                    si += 1u;
                }
                sym[si] = '\0';
                const char* a = q + si;
                while (*a == ' ' || *a == '\t')
                {
                    a += 1;
                }
                uint64_t add_bits = 0u;
                const bool add_ok = wf_corpus_parse_u64_hex_prefix(a, &add_bits, NULL);
                if (!off_ok || type[0] == '\0' || sym[0] == '\0' || !add_ok)
                {
                    ok = false;
                }
                else
                {
                    ok = wf_corpus_add_reloc(b, offset, type, sym, (int64_t)add_bits);
                }
            }
        }
        fclose(fp);
    }
    return ok;
}

static bool wf_corpus_is_nop(const char* mnemonic, const char* operands)
{
    bool nop = (strncmp(mnemonic, "nop", 3u) == 0) || (strcmp(mnemonic, "xchgw") == 0 && strcmp(operands, "%ax, %ax") == 0) ||
               (strcmp(mnemonic, "xchgl") == 0 && strcmp(operands, "%eax, %eax") == 0) ||
               (strcmp(mnemonic, "data16") == 0);
    return nop;
}

static bool wf_corpus_is_branch_mnemonic(const char* mnemonic)
{
    const bool j = mnemonic[0] == 'j' && mnemonic[1] != '\0';
    const bool loop = strncmp(mnemonic, "loop", 4u) == 0;
    const bool call = strcmp(mnemonic, "call") == 0 || strcmp(mnemonic, "callq") == 0;
    return j || loop || call;
}

static const char* wf_corpus_norm_mnemonic(const char* mnemonic, char* out, size_t cap)
{
    const char* result = out;
    if (strcmp(mnemonic, "callq") == 0)
    {
        snprintf(out, cap, "call");
    }
    else if (strcmp(mnemonic, "retq") == 0 || strcmp(mnemonic, "ret") == 0)
    {
        snprintf(out, cap, "ret");
    }
    else if (strcmp(mnemonic, "jmpq") == 0)
    {
        snprintf(out, cap, "jmp");
    }
    else if (strcmp(mnemonic, "leaveq") == 0)
    {
        snprintf(out, cap, "leave");
    }
    else if (strncmp(mnemonic, "movabs", 6u) == 0)
    {
        snprintf(out, cap, "mov%.3s", mnemonic + 6u);
    }
    else
    {
        snprintf(out, cap, "%s", mnemonic);
        result = out;
    }
    return result;
}

static uint32_t wf_corpus_mnemonic_width(const char* mnemonic)
{
    const size_t n = strlen(mnemonic);
    uint32_t width = 64u;
    if (n > 0u)
    {
        const char c = mnemonic[n - 1u];
        if (c == 'b' && (strncmp(mnemonic, "v", 1u) != 0 || strstr(mnemonic, "byte") != NULL))
        {
            width = 8u;
        }
        else if (c == 'w')
        {
            width = 16u;
        }
        else if (c == 'l')
        {
            width = 32u;
        }
        else if (c == 'q')
        {
            width = 64u;
        }
    }
    return width;
}

static bool wf_corpus_norm_imm_token(const char* token, uint32_t width, char* out, size_t cap)
{
    bool ok = false;
    if (token != NULL && token[0] == '$' && token[1] != '\0')
    {
        char* end = NULL;
        errno = 0;
        const long long v = strtoll(token + 1, &end, 0);
        if (errno == 0 && end != token + 1 && *end == '\0')
        {
            uint64_t u = (uint64_t)v;
            if (width == 8u)
            {
                u &= 0xFFu;
            }
            else if (width == 16u)
            {
                u &= 0xFFFFu;
            }
            else if (width == 32u)
            {
                u &= UINT32_MAX;
            }
            snprintf(out, cap, "$0x%llx", (unsigned long long)u);
            ok = true;
        }
    }
    return ok;
}

static bool wf_corpus_zero_idiom(const char* norm_mnem, const char* operands, char* out_mnem, size_t mnem_cap,
                                 char* out_ops, size_t ops_cap)
{
    bool zero = false;
    if (strcmp(norm_mnem, "xorl") == 0 || strcmp(norm_mnem, "xorq") == 0 || strcmp(norm_mnem, "xorb") == 0 ||
        strcmp(norm_mnem, "xorw") == 0)
    {
        const char* const comma = strchr(operands, ',');
        if (comma != NULL)
        {
            char a[64];
            const size_t al = (size_t)(comma - operands);
            snprintf(a, sizeof(a), "%.*s", (int)al, operands);
            wf_corpus_trim_inplace(a);
            char b[64];
            snprintf(b, sizeof(b), "%s", comma + 1);
            wf_corpus_trim_inplace(b);
            if (strcmp(a, b) == 0)
            {
                snprintf(out_mnem, mnem_cap, "zero");
                snprintf(out_ops, ops_cap, "%s", a);
                zero = true;
            }
        }
    }
    else if ((strcmp(norm_mnem, "xorps") == 0 || strcmp(norm_mnem, "pxor") == 0) && strstr(operands, ",") != NULL)
    {
        const char* const comma = strchr(operands, ',');
        char a[64];
        snprintf(a, sizeof(a), "%.*s", (int)(comma - operands), operands);
        wf_corpus_trim_inplace(a);
        char b[64];
        snprintf(b, sizeof(b), "%s", comma + 1);
        wf_corpus_trim_inplace(b);
        if (strcmp(a, b) == 0)
        {
            snprintf(out_mnem, mnem_cap, "zero");
            snprintf(out_ops, ops_cap, "%s", a);
            zero = true;
        }
    }
    else if (strcmp(norm_mnem, "movl") == 0 || strcmp(norm_mnem, "movq") == 0 || strcmp(norm_mnem, "movb") == 0 ||
             strcmp(norm_mnem, "movw") == 0)
    {
        const char* const comma = strchr(operands, ',');
        if (comma != NULL)
        {
            char a[64];
            snprintf(a, sizeof(a), "%.*s", (int)(comma - operands), operands);
            wf_corpus_trim_inplace(a);
            char b[64];
            snprintf(b, sizeof(b), "%s", comma + 1);
            wf_corpus_trim_inplace(b);
            if (strcmp(a, "$0x0") == 0 && b[0] == '%' && b[1] != '\0')
            {
                snprintf(out_mnem, mnem_cap, "zero");
                snprintf(out_ops, ops_cap, "%s", b);
                zero = true;
            }
        }
    }
    else if (strcmp(norm_mnem, "vpxord") == 0 || strcmp(norm_mnem, "vpxorq") == 0 || strcmp(norm_mnem, "vxorps") == 0 ||
             strcmp(norm_mnem, "vxorpd") == 0)
    {
        char parts[3][64];
        const char* p = operands;
        uint32_t pi = 0u;
        bool parts_ok = true;
        while (pi < 3u && p != NULL)
        {
            const char* const comma = strchr(p, ',');
            const size_t len = comma != NULL ? (size_t)(comma - p) : strlen(p);
            if (len >= sizeof(parts[0]))
            {
                parts_ok = false;
            }
            else
            {
                memcpy(parts[pi], p, len);
                parts[pi][len] = '\0';
                wf_corpus_trim_inplace(parts[pi]);
                pi += 1u;
            }
            p = comma != NULL ? comma + 1 : NULL;
        }
        if (parts_ok && pi == 3u && strcmp(parts[0], parts[1]) == 0 && strcmp(parts[1], parts[2]) == 0)
        {
            snprintf(out_mnem, mnem_cap, "zero");
            snprintf(out_ops, ops_cap, "%s", parts[0]);
            zero = true;
        }
    }
    return zero;
}

static void wf_corpus_normalize_operands(const char* operands_in, uint32_t width, char* out,
                                         size_t cap)
{
    char tmp[256];
    size_t ti = 0u;
    bool prev_space = false;
    for (const char* p = operands_in; *p != '\0' && ti + 1u < sizeof(tmp); p += 1u)
    {
        const char c = *p;
        if (c == ' ' || c == '\t')
        {
            if (!prev_space)
            {
                tmp[ti++] = ' ';
            }
            prev_space = true;
        }
        else
        {
            tmp[ti++] = c;
            prev_space = false;
        }
    }
    tmp[ti] = '\0';
    wf_corpus_trim_inplace(tmp);

    char result[256];
    result[0] = '\0';
    const char* p = tmp;
    while (*p != '\0')
    {
        const char* const comma = strchr(p, ',');
        const size_t span = comma != NULL ? (size_t)(comma - p) : strlen(p);
        char token[192];
        snprintf(token, sizeof(token), "%.*s", (int)span, p);
        wf_corpus_trim_inplace(token);
        char norm[192];
        char imm[96];
        if (wf_corpus_norm_imm_token(token, width, imm, sizeof(imm)))
        {
            snprintf(norm, sizeof(norm), "%s", imm);
        }
        else
        {
            snprintf(norm, sizeof(norm), "%s", token);
        }
        if (result[0] != '\0')
        {
            strncat(result, ", ", sizeof(result) - strlen(result) - 1u);
        }
        strncat(result, norm, sizeof(result) - strlen(result) - 1u);
        p = comma != NULL ? comma + 1 : "";
    }
    snprintf(out, cap, "%s", result);
}

static int wf_corpus_cmp_rel_sem(const void* a, const void* b)
{
    const WfCorpusRel* const ra = (const WfCorpusRel*)a;
    const WfCorpusRel* const rb = (const WfCorpusRel*)b;
    int c = 0;
    if (ra->instr_idx < rb->instr_idx)
    {
        c = -1;
    }
    else if (ra->instr_idx > rb->instr_idx)
    {
        c = 1;
    }
    else
    {
        c = strcmp(ra->type, rb->type);
        if (c == 0)
        {
            c = strcmp(ra->symbol, rb->symbol);
        }
        if (c == 0 && ra->addend < rb->addend)
        {
            c = -1;
        }
        else if (c == 0 && ra->addend > rb->addend)
        {
            c = 1;
        }
    }
    return c;
}

static int wf_corpus_cmp_func_by_addr(const void* a, const void* b)
{
    const WfCorpusElfSym* const fa = (const WfCorpusElfSym*)a;
    const WfCorpusElfSym* const fb = (const WfCorpusElfSym*)b;
    int c = 0;
    if (fa->value < fb->value)
    {
        c = -1;
    }
    else if (fa->value > fb->value)
    {
        c = 1;
    }
    else
    {
        c = strcmp(fa->name, fb->name);
    }
    return c;
}

static int wf_corpus_cmp_obj_func(const void* a, const void* b)
{
    const WfCorpusObjFunc* const fa = (const WfCorpusObjFunc*)a;
    const WfCorpusObjFunc* const fb = (const WfCorpusObjFunc*)b;
    return strcmp(fa->name, fb->name);
}

static uint32_t wf_corpus_find_insn_at_or_after(const WfCorpusObjBuild* b, uint32_t first, uint32_t end,
                                                uint64_t target)
{
    uint32_t lo = first;
    uint32_t hi = end;
    while (lo < hi)
    {
        const uint32_t mid = lo + ((hi - lo) >> 1);
        if (b->insns[mid].addr < target)
        {
            lo = mid + 1u;
        }
        else
        {
            hi = mid;
        }
    }
    return lo;
}

static bool wf_corpus_ops_eq(const WfCorpusIns* in, const char* mnemonic, const char* operands)
{
    char a[256];
    size_t ti = 0u;
    bool prev_space = false;
    for (const char* p = in->operands; *p != '\0' && ti + 1u < sizeof(a); p += 1u)
    {
        const char c = (*p == '\t') ? ' ' : *p;
        if (c == ' ')
        {
            if (!prev_space && ti != 0u)
            {
                a[ti++] = ' ';
            }
            prev_space = true;
        }
        else
        {
            a[ti++] = c;
            prev_space = false;
        }
    }
    if (ti != 0u && a[ti - 1u] == ' ')
    {
        ti -= 1u;
    }
    a[ti] = '\0';
    return strcmp(in->mnemonic, mnemonic) == 0 && strcmp(a, operands) == 0;
}

static bool wf_corpus_table_add(WfCorpusObjBuild* b, const WfCorpusTable* t)
{
    bool ok = false;
    if (b->table_count == b->table_cap)
    {
        const uint32_t ncap = b->table_cap == 0u ? 8u : b->table_cap * 2u;
        WfCorpusTable* const grown = (WfCorpusTable*)realloc(b->tables, (size_t)ncap * sizeof(WfCorpusTable));
        if (grown != NULL)
        {
            b->tables = grown;
            b->table_cap = ncap;
        }
    }
    if (b->table_count < b->table_cap)
    {
        b->tables[b->table_count++] = *t;
        ok = true;
    }
    return ok;
}

// Recognizes the fixed switch dispatch sequence emitted by wf_emit_switch_table_cold: index in %eax,
// cmpl $max, %eax; ja default; leaq table+4(%rip), %r11; leaq (%r11,%rax,4), %r11;
// movslq -4(%r11), %rax; addq %r11, %rax; jmpq *%rax; followed by 4-byte signed entry offsets.
static bool wf_corpus_detect_table(const WfCorpusObjBuild* b, uint32_t from, uint32_t to, uint32_t* out_jmp,
                                   WfCorpusTable* out_table)
{
    bool found = false;
    for (uint32_t ii = from + 6u; ii < to && !found; ii += 1u)
    {
        const WfCorpusIns* const jmp = &b->insns[ii];
        if ((strcmp(jmp->mnemonic, "jmpq") == 0 || strcmp(jmp->mnemonic, "jmp") == 0) && strcmp(jmp->operands, "*%rax") == 0 &&
            wf_corpus_ops_eq(&b->insns[ii - 1u], "addq", "%r11, %rax") &&
            wf_corpus_ops_eq(&b->insns[ii - 2u], "movslq", "-0x4(%r11), %rax") &&
            wf_corpus_ops_eq(&b->insns[ii - 3u], "leaq", "(%r11,%rax,4), %r11") &&
            b->insns[ii - 4u].mnemonic[0] == 'l' && strcmp(b->insns[ii - 4u].mnemonic, "leaq") == 0 &&
            b->insns[ii - 5u].mnemonic[0] == 'j' && strcmp(b->insns[ii - 5u].mnemonic, "ja") == 0 &&
            strcmp(b->insns[ii - 6u].mnemonic, "cmpl") == 0)
        {
            const WfCorpusIns* const lea = &b->insns[ii - 4u];
            const WfCorpusIns* const cmp = &b->insns[ii - 6u];
            char* disp_end = NULL;
            errno = 0;
            const long long disp = strtoll(lea->operands, &disp_end, 0);
            char* imm_end = NULL;
            errno = 0;
            const long long imm = cmp->operands[0] == '$' ? strtoll(cmp->operands + 1, &imm_end, 0) : -1;
            const uint64_t lea_target = lea->addr + lea->size + (uint64_t)(int64_t)disp;
            const uint64_t table_start = jmp->addr + jmp->size;
            const uint64_t entries64 = imm >= 0 ? (uint64_t)imm + 1u : 0u;
            const uint64_t text_end = b->elf.text_addr + b->elf.text_size;
            if (disp_end != NULL && strncmp(disp_end, "(%rip), %r11", 12u) == 0 && imm_end != NULL &&
                strcmp(imm_end, ", %eax") == 0 && disp_end != lea->operands && lea_target == table_start + 4u &&
                entries64 > 0u && entries64 <= 65536u)
            {
                const uint64_t table_end = table_start + entries64 * 4u;
                if (table_end <= text_end && table_end > table_start)
                {
                    out_table->start = table_start;
                    out_table->end = table_end;
                    out_table->entries = (uint32_t)entries64;
                    out_table->dispatch_addr = jmp->addr;
                    *out_jmp = ii;
                    found = true;
                }
            }
        }
    }
    return found;
}

static bool wf_corpus_decode_text(WfCorpusObjBuild* b, const char* obj_path, const char* objdump_bin,
                                  const char* tmp_dir, char* err, size_t err_cap)
{
    bool ok = true;
    uint64_t cursor = b->elf.text_addr;
    const uint64_t text_end = b->elf.text_addr + b->elf.text_size;
    uint32_t seg = 0u;
    while (ok && cursor < text_end)
    {
        char out_path[4096];
        char start_arg[40], stop_arg[40];
        snprintf(out_path, sizeof(out_path), "%s/corpus_seg_%u_%u.txt", tmp_dir, (unsigned)getpid(), seg);
        snprintf(start_arg, sizeof(start_arg), "--start-address=0x%llx", (unsigned long long)cursor);
        snprintf(stop_arg, sizeof(stop_arg), "--stop-address=0x%llx", (unsigned long long)text_end);
        char* const av[] = { (char*)objdump_bin, "-d", "-r", start_arg, stop_arg, (char*)obj_path, NULL };
        const uint32_t mark_insn = b->insn_count;
        const uint32_t mark_rel = b->objdump_rel_count;
        if (wf_corpus_run_cmd(av, out_path) != 0 || !wf_corpus_parse_objdump_text(out_path, b))
        {
            snprintf(err, err_cap, "llvm-objdump failed while decoding '%s' at 0x%llx", obj_path,
                     (unsigned long long)cursor);
            ok = false;
        }
        else
        {
            uint32_t jmp_idx = 0u;
            WfCorpusTable table;
            memset(&table, 0, sizeof(table));
            if (wf_corpus_detect_table(b, mark_insn, b->insn_count, &jmp_idx, &table))
            {
                uint32_t keep = mark_insn;
                while (keep < b->insn_count && b->insns[keep].addr < table.start)
                {
                    keep += 1u;
                }
                uint32_t rkeep = mark_rel;
                for (uint32_t ri = mark_rel; ri < b->objdump_rel_count; ri += 1u)
                {
                    if (b->objdump_rel_offsets[ri] < table.start)
                    {
                        b->objdump_rel_offsets[rkeep] = b->objdump_rel_offsets[ri];
                        memcpy(b->objdump_rel_types[rkeep], b->objdump_rel_types[ri], 40u);
                        rkeep += 1u;
                    }
                }
                b->insn_count = keep;
                b->objdump_rel_count = rkeep;
                if (!wf_corpus_table_add(b, &table))
                {
                    snprintf(err, err_cap, "out of memory recording inline jump table");
                    ok = false;
                }
                else
                {
                    cursor = table.end;
                    seg += 1u;
                }
            }
            else
            {
                if (b->insn_count == mark_insn)
                {
                    snprintf(err, err_cap, "llvm-objdump decoded no instruction at 0x%llx in '%s'",
                             (unsigned long long)cursor, obj_path);
                    ok = false;
                }
                else
                {
                    cursor = text_end;
                }
            }
        }
        (void)unlink(out_path);
    }
    return ok;
}

static uint32_t wf_corpus_find_insn_containing(const WfCorpusObjBuild* b, uint64_t addr)
{
    uint32_t result = UINT32_MAX;
    uint32_t lo = 0u;
    uint32_t hi = b->insn_count;
    while (lo < hi)
    {
        const uint32_t mid = lo + ((hi - lo) >> 1);
        if (b->insns[mid].addr <= addr)
        {
            lo = mid + 1u;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo > 0u)
    {
        const WfCorpusIns* const in = &b->insns[lo - 1u];
        if (addr >= in->addr && addr < in->addr + in->size)
        {
            result = lo - 1u;
        }
    }
    return result;
}

static bool wf_corpus_func_contains(const WfCorpusElfInfo* elf, uint64_t addr, uint32_t* out_index)
{
    bool found = false;
    uint32_t lo = 0u;
    uint32_t hi = elf->func_count;
    while (lo < hi)
    {
        const uint32_t mid = lo + ((hi - lo) >> 1);
        if (elf->funcs[mid].value <= addr)
        {
            lo = mid + 1u;
        }
        else
        {
            hi = mid;
        }
    }
    if (lo > 0u)
    {
        const WfCorpusElfSym* const f = &elf->funcs[lo - 1u];
        if (addr >= f->value && addr < f->value + f->size)
        {
            if (out_index != NULL)
            {
                *out_index = lo - 1u;
            }
            found = true;
        }
    }
    return found;
}

static bool wf_corpus_range_in_tables(const WfCorpusObjBuild* b, uint64_t lo, uint64_t hi)
{
    bool ok = true;
    uint64_t cursor = lo;
    while (ok && cursor < hi)
    {
        bool progressed = false;
        for (uint32_t ti = 0u; ti < b->table_count; ti += 1u)
        {
            const WfCorpusTable* const t = &b->tables[ti];
            if (t->start <= cursor && cursor < t->end)
            {
                cursor = t->end < hi ? t->end : hi;
                progressed = true;
            }
        }
        if (!progressed)
        {
            ok = false;
        }
    }
    return ok && cursor == hi;
}

static bool wf_corpus_func_coverage(const WfCorpusObjBuild* b, uint64_t fstart, uint64_t fend, uint32_t first,
                                    uint32_t end)
{
    bool ok = first < end && b->insns[first].addr == fstart;
    uint64_t cursor = fstart;
    for (uint32_t i = first; i < end && ok; i += 1u)
    {
        const WfCorpusIns* const in = &b->insns[i];
        if (in->addr > cursor)
        {
            ok = wf_corpus_range_in_tables(b, cursor, in->addr);
        }
        else if (in->addr < cursor)
        {
            ok = false;
        }
        if (ok)
        {
            const uint64_t nxt = in->addr + in->size;
            if (nxt > fend)
            {
                ok = false;
            }
            else
            {
                cursor = nxt;
            }
        }
    }
    if (ok && cursor < fend)
    {
        ok = wf_corpus_range_in_tables(b, cursor, fend);
    }
    return ok && cursor == fend;
}

static bool wf_corpus_build_obj(const char* obj_path, const char* objdump_bin, const char* readobj_bin,
                                const char* tmp_dir, WfCorpusObj* out, char* err, size_t err_cap)
{
    bool ok = false;
    WfCorpusObjBuild b;
    memset(&b, 0, sizeof(b));
    memset(out, 0, sizeof(*out));
    if (err != NULL && err_cap > 0u)
    {
        err[0] = '\0';
    }
    char readobj_out[4096];
    snprintf(readobj_out, sizeof(readobj_out), "%s/corpus_readobj_%u.txt", tmp_dir, (unsigned)getpid());
    char* const av_r[] = { (char*)readobj_bin, "-r", (char*)obj_path, NULL };
    if (!wf_corpus_elf_parse(obj_path, &b.elf))
    {
        snprintf(err, err_cap, "cannot parse ELF64 object '%s'", obj_path);
    }
    else if (!wf_corpus_decode_text(&b, obj_path, objdump_bin, tmp_dir, err, err_cap))
    {
    }
    else if (wf_corpus_run_cmd(av_r, readobj_out) != 0 || !wf_corpus_parse_readobj_relocs(readobj_out, &b))
    {
        snprintf(err, err_cap, "llvm-readobj -r failed or produced unreadable relocations for '%s'", obj_path);
    }
    else
    {
        qsort(b.elf.funcs, b.elf.func_count, sizeof(WfCorpusElfSym), wf_corpus_cmp_func_by_addr);
        bool decoded_ok = b.insn_count > 0u && b.elf.func_count > 0u;
        for (uint32_t i = 0u; i < b.insn_count && decoded_ok; i += 1u)
        {
            if (wf_corpus_func_contains(&b.elf, b.insns[i].addr, NULL))
            {
                decoded_ok = strcmp(b.insns[i].mnemonic, "(bad)") != 0 &&
                             strcmp(b.insns[i].mnemonic, "<unknown>") != 0 && b.insns[i].size != 0u;
                if (!decoded_ok)
                {
                    snprintf(err, err_cap, "llvm-objdump reported an undecodable instruction '%s' at 0x%llx in '%s'",
                             b.insns[i].mnemonic, (unsigned long long)b.insns[i].addr, obj_path);
                }
            }
        }
        if (!decoded_ok)
        {
            if (err[0] == '\0')
            {
                snprintf(err, err_cap, "llvm-objdump reported an undecodable instruction in '%s'", obj_path);
            }
        }
        else if (b.elf.rela_text_entries != b.rel_count)
        {
            snprintf(err, err_cap, "ELF .rela.text has %llu entries but llvm-readobj reported %u",
                     (unsigned long long)b.elf.rela_text_entries, b.rel_count);
        }
        else if (b.objdump_rel_count != b.rel_count)
        {
            snprintf(err, err_cap, "llvm-objdump -r reported %u .rela.text entries, llvm-readobj %u",
                     b.objdump_rel_count, b.rel_count);
        }
        else
        {
            bool relcross_ok = true;
            for (uint32_t i = 0u; i < b.rel_count && relcross_ok; i += 1u)
            {
                relcross_ok = b.elf.text_addr + b.rels[i].offset == b.objdump_rel_offsets[i] &&
                              strcmp(b.rels[i].type, b.objdump_rel_types[i]) == 0;
            }
            if (!relcross_ok)
            {
                snprintf(err, err_cap, "llvm-objdump -r and llvm-readobj -r disagree on .rela.text entries");
            }
            else
            {
                const uint64_t text_start = b.elf.text_addr;
                const uint64_t text_end = b.elf.text_addr + b.elf.text_size;
                bool sizes_ok = b.insn_count > 0u && b.insns[0].addr >= text_start && b.insns[0].addr < text_end;
                for (uint32_t i = 0u; i < b.insn_count && sizes_ok; i += 1u)
                {
                    sizes_ok = b.insns[i].size != 0u && b.insns[i].addr <= text_end &&
                               b.insns[i].size <= text_end - b.insns[i].addr;
                }
                for (uint32_t ti = 0u; ti < b.table_count && sizes_ok; ti += 1u)
                {
                    sizes_ok = b.tables[ti].start >= text_start && b.tables[ti].end <= text_end &&
                               b.tables[ti].end > b.tables[ti].start &&
                               (b.tables[ti].end - b.tables[ti].start) == (uint64_t)b.tables[ti].entries * 4u;
                }
                bool attach_ok = sizes_ok;
                for (uint32_t ri = 0u; ri < b.rel_count && attach_ok; ri += 1u)
                {
                    const uint64_t abs_off = text_start + b.rels[ri].offset;
                    const uint32_t ii = wf_corpus_find_insn_containing(&b, abs_off);
                    if (ii != UINT32_MAX)
                    {
                        b.rels[ri].instr_idx = ii;
                    }
                    else
                    {
                        attach_ok = false;
                    }
                }
                if (!attach_ok)
                {
                    snprintf(err, err_cap, "a .rela.text entry does not lie inside a decoded instruction in '%s'", obj_path);
                }
                else
                {
                    // Sort relocations by instruction and precompute each instruction's relocation slice.
                    if (b.rel_count > 1u)
                    {
                        qsort(b.rels, b.rel_count, sizeof(WfCorpusRel), wf_corpus_cmp_rel_sem);
                    }
                    uint32_t* const rel_start = (uint32_t*)malloc((size_t)(b.insn_count == 0u ? 1u : b.insn_count) * sizeof(uint32_t));
                    uint32_t* const rel_count = (uint32_t*)calloc(b.insn_count == 0u ? 1u : b.insn_count, sizeof(uint32_t));
                    bool relmap_ok = rel_start != NULL && rel_count != NULL;
                    if (relmap_ok)
                    {
                        for (uint32_t ri = 0u; ri < b.rel_count; ri += 1u)
                        {
                            const uint32_t ii = b.rels[ri].instr_idx;
                            if (rel_count[ii] == 0u)
                            {
                                rel_start[ii] = ri;
                            }
                            rel_count[ii] += 1u;
                        }
                    }
                    // Build per-function canonical semantic text.
                    WfCorpusObjFunc* const funcs =
                        relmap_ok ? (WfCorpusObjFunc*)calloc(b.elf.func_count == 0u ? 1u : b.elf.func_count, sizeof(WfCorpusObjFunc)) : NULL;
                    if (funcs == NULL)
                    {
                        snprintf(err, err_cap, "out of memory for object function table");
                    }
                    else
                    {
                        uint32_t fout = 0u;
                        bool funcs_ok = true;
                        for (uint32_t fi = 0u; fi < b.elf.func_count && funcs_ok; fi += 1u)
                        {
                            const WfCorpusElfSym* const fsym = &b.elf.funcs[fi];
                            const uint32_t first = wf_corpus_find_insn_at_or_after(&b, 0u, b.insn_count, fsym->value);
                            const uint32_t end = wf_corpus_find_insn_at_or_after(&b, first, b.insn_count,
                                                                                   fsym->value + fsym->size);
                            const bool covered = wf_corpus_func_coverage(&b, fsym->value, fsym->value + fsym->size, first,
                                                                         end);
                            if (!covered)
                            {
                                snprintf(err, err_cap,
                                         "function '%s' at 0x%llx has undecoded or overlapping bytes", fsym->name,
                                         (unsigned long long)fsym->value);
                                funcs_ok = false;
                            }
                            else
                            {
                                WfCorpusObjFunc* const of = &funcs[fout];
                                snprintf(of->name, sizeof(of->name), "%s", fsym->name);
                                of->bytes = fsym->size;
                                WfCorpusStr canon;
                                wf_corpus_str_init(&canon);
                                // NOP instructions are not assigned a semantic ordinal; branch targets landing on
                                // padding resolve to the next semantic instruction.
                                uint32_t sem = 0u;
                                for (uint32_t ii = first; ii < end && funcs_ok; ii += 1u)
                                {
                                    WfCorpusIns* const in = &b.insns[ii];
                                    in->is_nop = wf_corpus_is_nop(in->mnemonic, in->operands);
                                    if (in->is_nop)
                                    {
                                        in->sem_idx = UINT32_MAX;
                                        out->total_nops += 1u;
                                    }
                                    else
                                    {
                                        in->sem_idx = sem;
                                        sem += 1u;
                                        out->total_insns += 1u;
                                    }
                                }
                                of->insn_count = sem;
                                for (uint32_t ii = first; ii < end && funcs_ok; ii += 1u)
                                {
                                    WfCorpusIns* const in = &b.insns[ii];
                                    if (in->is_nop)
                                    {
                                        continue;
                                    }
                                    char nm[48];
                                    wf_corpus_norm_mnemonic(in->mnemonic, nm, sizeof(nm));
                                    const uint32_t width = wf_corpus_mnemonic_width(nm);
                                    char ops[256];
                                    wf_corpus_normalize_operands(in->operands, width, ops, sizeof(ops));
                                    char zm[48], zo[256];
                                    if (wf_corpus_zero_idiom(nm, ops, zm, sizeof(zm), zo, sizeof(zo)))
                                    {
                                        snprintf(nm, sizeof(nm), "%s", zm);
                                        snprintf(ops, sizeof(ops), "%s", zo);
                                    }
                                    // Relocations are already sorted by (instruction, type, symbol, addend).
                                    const uint32_t owned_first = rel_count[ii] != 0u ? rel_start[ii] : UINT32_MAX;
                                    const uint32_t owned_count = rel_count[ii];
                                    in->rel_first = owned_first;
                                    in->rel_count = owned_count;
                                    in->is_branch = wf_corpus_is_branch_mnemonic(nm);
                                    if (in->is_branch)
                                    {
                                        out->total_branches += 1u;
                                    }
                                    // Resolve direct branch targets to semantic ordinals; external calls keep symbol addends.
                                    if (in->is_branch && ops[0] != '*')
                                    {
                                        char new_ops[256];
                                        if (owned_count != 0u)
                                        {
                                            const WfCorpusRel* const rr = &b.rels[owned_first];
                                            snprintf(new_ops, sizeof(new_ops), "@rel:%s:%s:%lld", rr->type, rr->symbol,
                                                     (long long)rr->addend);
                                            snprintf(ops, sizeof(ops), "%s", new_ops);
                                        }
                                        else
                                        {
                                            const char* const target_tok = ops;
                                            uint64_t target = 0u;
                                            const bool t_ok = wf_corpus_parse_u64_hex_prefix(target_tok, &target, NULL);
                                            if (!t_ok)
                                            {
                                                snprintf(err, err_cap, "unresolved branch target '%s' in '%s' at 0x%llx", ops,
                                                         fsym->name, (unsigned long long)in->addr);
                                                funcs_ok = false;
                                                break;
                                            }
                                            const uint64_t fend = fsym->value + fsym->size;
                                            if (target == fend)
                                            {
                                                snprintf(ops, sizeof(ops), "@L%u", sem);
                                            }
                                            else
                                            {
                                                // Match a sibling/other function entry for tail calls.
                                                bool other_func = false;
                                                char target_name[256];
                                                target_name[0] = '\0';
                                                uint32_t flo = 0u;
                                                uint32_t fhi = b.elf.func_count;
                                                while (flo < fhi)
                                                {
                                                    const uint32_t fmid = flo + ((fhi - flo) >> 1);
                                                    if (b.elf.funcs[fmid].value < target)
                                                    {
                                                        flo = fmid + 1u;
                                                    }
                                                    else
                                                    {
                                                        fhi = fmid;
                                                    }
                                                }
                                                if (flo < b.elf.func_count && b.elf.funcs[flo].value == target &&
                                                    flo != fi)
                                                {
                                                    snprintf(target_name, sizeof(target_name), "%s", b.elf.funcs[flo].name);
                                                    other_func = true;
                                                }
                                                if (other_func)
                                                {
                                                    snprintf(ops, sizeof(ops), "@F:%s", target_name);
                                                }
                                                else
                                                {
                                                    uint32_t ti = wf_corpus_find_insn_at_or_after(&b, first, end, target);
                                                    bool boundary = false;
                                                    uint32_t mapped = sem;
                                                    if (ti < end)
                                                    {
                                                        if (b.insns[ti].addr == target)
                                                        {
                                                            boundary = true;
                                                        }
                                                        else if (ti > first && b.insns[ti - 1u].addr < target &&
                                                                 target < b.insns[ti - 1u].addr + b.insns[ti - 1u].size)
                                                        {
                                                            boundary = false;
                                                        }
                                                        if (boundary)
                                                        {
                                                            while (ti < end && b.insns[ti].is_nop)
                                                            {
                                                                ti += 1u;
                                                            }
                                                            mapped = ti < end ? b.insns[ti].sem_idx : sem;
                                                        }
                                                    }
                                                    if (!boundary)
                                                    {
                                                        snprintf(err, err_cap,
                                                                 "branch at 0x%llx in '%s' targets 0x%llx, not an instruction boundary",
                                                                 (unsigned long long)in->addr, fsym->name,
                                                                 (unsigned long long)target);
                                                        funcs_ok = false;
                                                        break;
                                                    }
                                                    snprintf(ops, sizeof(ops), "@L%u", mapped);
                                                }
                                            }
                                        }
                                    }
                                    wf_corpus_str_printf(&canon, "i%u|%s|%s\n", in->sem_idx, nm, ops);
                                    for (uint32_t oi = 0u; oi < owned_count; oi += 1u)
                                    {
                                        const WfCorpusRel* const rr = &b.rels[owned_first + oi];
                                        wf_corpus_str_printf(&canon, "r%u|%u|%s|%s|%lld\n", in->sem_idx, oi, rr->type,
                                                             rr->symbol, (long long)rr->addend);
                                        of->reloc_count += 1u;
                                    }
                                }
                                // Inline jump tables are data: normalize each entry to its semantic target ordinal.
                                for (uint32_t ti = 0u; ti < b.table_count && funcs_ok; ti += 1u)
                                {
                                    const WfCorpusTable* const tab = &b.tables[ti];
                                    if (tab->start >= fsym->value && tab->start < fsym->value + fsym->size)
                                    {
                                        if (tab->end > fsym->value + fsym->size ||
                                            tab->start < b.elf.text_addr ||
                                            tab->end - b.elf.text_addr > b.elf.text_size)
                                        {
                                            snprintf(err, err_cap, "jump table in '%s' is outside its function", fsym->name);
                                            funcs_ok = false;
                                        }
                                        for (uint32_t ei = 0u; ei < tab->entries && funcs_ok; ei += 1u)
                                        {
                                            const uint64_t byte_off = (tab->start - b.elf.text_addr) + (uint64_t)ei * 4u;
                                            int32_t rel = 0;
                                            memcpy(&rel, b.elf.text_data + byte_off, 4u);
                                            const uint64_t base = tab->start + 4u + (uint64_t)ei * 4u;
                                            const uint64_t target = (uint64_t)((int64_t)base + (int64_t)rel);
                                            uint32_t mapped = 0u;
                                            bool found_target = false;
                                            if (target >= fsym->value && target < fsym->value + fsym->size)
                                            {
                                                uint32_t k = wf_corpus_find_insn_at_or_after(&b, first, end, target);
                                                if (k < end && b.insns[k].addr == target)
                                                {
                                                    while (k < end && b.insns[k].is_nop)
                                                    {
                                                        k += 1u;
                                                    }
                                                    mapped = k < end ? b.insns[k].sem_idx : sem;
                                                    found_target = true;
                                                }
                                            }
                                            if (!found_target)
                                            {
                                                snprintf(err, err_cap,
                                                         "jump table entry %u in '%s' targets 0x%llx, not an instruction boundary",
                                                         ei, fsym->name, (unsigned long long)target);
                                                funcs_ok = false;
                                            }
                                            else
                                            {
                                                wf_corpus_str_printf(&canon, "t%u|@L%u\n", ei, mapped);
                                            }
                                        }
                                    }
                                }
                                if (!funcs_ok || canon.failed)
                                {
                                    wf_corpus_str_free(&canon);
                                    funcs_ok = false;
                                }
                                else
                                {
                                    of->canon = canon.data;
                                    of->canon_lines = sem;
                                    fout += 1u;
                                }
                            }
                        }
                        free(rel_start);
                        free(rel_count);
                        if (funcs_ok)
                        {
                            // Relocations outside any function would indicate malformed .text; fail explicitly.
                            bool all_in_func = true;
                            for (uint32_t ri = 0u; ri < b.rel_count && all_in_func; ri += 1u)
                            {
                                all_in_func = b.rels[ri].instr_idx != UINT32_MAX;
                            }
                            if (!all_in_func)
                            {
                                snprintf(err, err_cap, "relocation outside a decoded function in '%s'", obj_path);
                                funcs_ok = false;
                            }
                        }
                        if (funcs_ok)
                        {
                            qsort(funcs, fout, sizeof(WfCorpusObjFunc), wf_corpus_cmp_obj_func);
                            out->funcs = funcs;
                            out->func_count = fout;
                            out->total_relocs = b.rel_count;
                            out->text_bytes = b.elf.text_size;
                            WfCorpusSha256 sha;
                            wf_corpus_sha256_init(&sha);
                            for (uint32_t fi = 0u; fi < fout; fi += 1u)
                            {
                                wf_corpus_sha256_update(&sha, (const uint8_t*)funcs[fi].name, strlen(funcs[fi].name));
                                wf_corpus_sha256_update(&sha, (const uint8_t*)"\n", 1u);
                                wf_corpus_sha256_update(&sha, (const uint8_t*)funcs[fi].canon, strlen(funcs[fi].canon));
                            }
                            uint8_t dig[32];
                            wf_corpus_sha256_final(&sha, dig);
                            wf_corpus_hex(dig, 32u, out->digest);
                            ok = true;
                        }
                        else
                        {
                            for (uint32_t fi = 0u; fi < fout; fi += 1u)
                            {
                                free(funcs[fi].canon);
                            }
                            free(funcs);
                        }
                    }
                }
            }
        }
    }
    (void)unlink(readobj_out);
    wf_corpus_obj_build_free(&b);
    if (!ok && out->funcs != NULL)
    {
        for (uint32_t fi = 0u; fi < out->func_count; fi += 1u)
        {
            free(out->funcs[fi].canon);
        }
        free(out->funcs);
        memset(out, 0, sizeof(*out));
    }
    return ok;
}

static void wf_corpus_obj_free(WfCorpusObj* obj)
{
    for (uint32_t fi = 0u; fi < obj->func_count; fi += 1u)
    {
        free(obj->funcs[fi].canon);
    }
    free(obj->funcs);
    memset(obj, 0, sizeof(*obj));
}

static bool wf_corpus_obj_compare(const WfCorpusObj* a, const WfCorpusObj* b, char* err, size_t err_cap)
{
    bool ok = true;
    uint32_t ia = 0u;
    uint32_t ib = 0u;
    while (ok && (ia < a->func_count || ib < b->func_count))
    {
        const char* const na = ia < a->func_count ? a->funcs[ia].name : NULL;
        const char* const nb = ib < b->func_count ? b->funcs[ib].name : NULL;
        if (na == NULL || (nb != NULL && strcmp(na, nb) > 0))
        {
            snprintf(err, err_cap, "reference has an extra function '%s'", nb);
            ok = false;
        }
        else if (nb == NULL || strcmp(na, nb) < 0)
        {
            snprintf(err, err_cap, "candidate is missing function '%s'", na);
            ok = false;
        }
        else if (strcmp(a->funcs[ia].canon, b->funcs[ib].canon) != 0)
        {
            const char* pa = a->funcs[ia].canon;
            const char* pb = b->funcs[ib].canon;
            uint32_t line = 1u;
            while (*pa != '\0' && *pb != '\0' && *pa == *pb)
            {
                if (*pa == '\n')
                {
                    line += 1u;
                }
                pa += 1u;
                pb += 1u;
            }
            const char* const ea = strchr(pa, '\n');
            const char* const eb = strchr(pb, '\n');
            char la[160], lb[160];
            snprintf(la, sizeof(la), "%.*s", ea != NULL ? (int)(ea - pa) : (int)strlen(pa), pa);
            snprintf(lb, sizeof(lb), "%.*s", eb != NULL ? (int)(eb - pb) : (int)strlen(pb), pb);
            snprintf(err, err_cap, "function '%s' differs at line %u: reference='%s' candidate='%s'", na, line, la, lb);
            ok = false;
        }
        else
        {
            ia += 1u;
            ib += 1u;
        }
    }
    return ok;
}
