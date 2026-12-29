// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Pure-C ELF64 relocatable object renamer for buster-cc's debug copy (#6180, #6604).
//
// Moves every code and data section of the debug copy (.text*, .rodata*, .data*, .bss*, plus their .rela.*
// relocation sections) into .<base>.wf_dbg_z_<rest> so the linker places the debug engine strictly behind the
// plain engine without moving any plain hot address or 4 KiB page placement, and prefixes every defined non-section,
// non-file symbol (except the debug entry point wf_cc_dbg_run) with wf_dbg_ so wf_bench --check-placements and
// debuggers see distinct names for the two copies. Keeps every section and symbol index unchanged so all
// relocations, sh_link/sh_info references and SHT_LLVM_ADDRSIG tables remain valid without rewriting.
#pragma once

#include <elf.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct WfDbgObjBuf WfDbgObjBuf;
struct WfDbgObjBuf
{
    uint8_t* data;
    size_t len;
    size_t cap;
};

static bool wf_dbg_obj_buf_append(WfDbgObjBuf* buf, const void* src, size_t n)
{
    bool ok = true;
    if (n > 0u)
    {
        if (buf->len + n > buf->cap)
        {
            size_t next = buf->cap == 0u ? 4096u : buf->cap * 2u;
            while (next < buf->len + n)
            {
                next *= 2u;
            }
            uint8_t* const p = (uint8_t*)realloc(buf->data, next);
            if (p == NULL)
            {
                ok = false;
            }
            else
            {
                buf->data = p;
                buf->cap = next;
            }
        }
        if (ok)
        {
            memcpy(buf->data + buf->len, src, n);
            buf->len += n;
        }
    }
    return ok;
}

static bool wf_dbg_obj_buf_str(WfDbgObjBuf* buf, const char* s, uint32_t* out_off)
{
    *out_off = (uint32_t)buf->len;
    return wf_dbg_obj_buf_append(buf, s, strlen(s) + 1u);
}

// Formats the renamed section name for OLD into DST[0..CAP). Returns true if the section is renamed.
// The trailing "_z" ensures renamed ".text.unlikely" becomes ".text.wf_dbg_unlikely_z", which does not match
// GNU ld's "*(.text.unlikely .text.*_unlikely .text.unlikely.*)" rule and stays strictly behind the plain copy.
static bool wf_dbg_obj_rename_section_name(const char* old, char* dst, size_t cap)
{
    static const char* const bases[4] = { ".text", ".rodata", ".data", ".bss" };
    static const char* const bare[4] = { ".text.wf_dbg_text_z", ".rodata.wf_dbg_rodata_z", ".data.wf_dbg_data_z", ".bss.wf_dbg_bss_z" };
    static const char* const pref[4] = { ".text.wf_dbg_", ".rodata.wf_dbg_", ".data.wf_dbg_", ".bss.wf_dbg_" };
    const bool is_rela = strncmp(old, ".rela.", 6u) == 0;
    const char* const core = is_rela ? old + 5u : old;
    bool renamed = false;
    for (uint32_t i = 0u; !renamed && i < 4u; i += 1u)
    {
        const size_t blen = strlen(bases[i]);
        const size_t plen = strlen(pref[i]);
        if (strcmp(core, bases[i]) == 0)
        {
            const int n = snprintf(dst, cap, "%s%s", is_rela ? ".rela" : "", bare[i]);
            renamed = n > 0 && (size_t)n < cap;
        }
        else if (strncmp(core, bases[i], blen) == 0 && core[blen] == '.' && strncmp(core, pref[i], plen) != 0)
        {
            const int n = snprintf(dst, cap, "%s%s%s_z", is_rela ? ".rela" : "", pref[i], core + blen + 1u);
            renamed = n > 0 && (size_t)n < cap;
        }
    }
    return renamed;
}

static bool wf_dbg_obj_should_prefix_sym(const Elf64_Sym* sym, const char* name)
{
    const bool defined = sym->st_shndx != SHN_UNDEF;
    const uint8_t stype = (uint8_t)ELF64_ST_TYPE(sym->st_info);
    const bool skip_type = stype == STT_SECTION || stype == STT_FILE;
    const bool keep_entry = strcmp(name, "wf_cc_dbg_run") == 0;
    const bool already = strncmp(name, "wf_dbg_", 7u) == 0 || name[0] == '.' || name[0] == '\0';
    return defined && !skip_type && !keep_entry && !already;
}

static uint8_t* wf_dbg_obj_read_all(const char* path, size_t* out_len)
{
    uint8_t* buf = NULL;
    FILE* const f = fopen(path, "rb");
    if (f != NULL)
    {
        if (fseek(f, 0, SEEK_END) == 0)
        {
            const long sz = ftell(f);
            if (sz > 0 && fseek(f, 0, SEEK_SET) == 0)
            {
                uint8_t* const p = (uint8_t*)malloc((size_t)sz);
                if (p != NULL && fread(p, 1u, (size_t)sz, f) == (size_t)sz)
                {
                    buf = p;
                    *out_len = (size_t)sz;
                }
                else
                {
                    free(p);
                }
            }
        }
        fclose(f);
    }
    return buf;
}

static bool wf_dbg_obj_write_all(const char* path, const uint8_t* data, size_t len)
{
    bool ok = false;
    FILE* const f = fopen(path, "wb");
    if (f != NULL)
    {
        ok = fwrite(data, 1u, len, f) == len;
        ok = fclose(f) == 0 && ok;
    }
    return ok;
}

// Renames sections and defined symbols of ELF64 ET_REL object IN_PATH into OUT_PATH.
static bool wf_dbg_rename_obj(const char* in_path, const char* out_path, char* err, size_t err_cap)
{
    bool ok = false;
    size_t in_len = 0u;
    uint8_t* const raw = wf_dbg_obj_read_all(in_path, &in_len);
    WfDbgObjBuf new_shstr = { 0 };
    WfDbgObjBuf new_str = { 0 };
    uint8_t* out_img = NULL;
    if (raw == NULL || in_len < sizeof(Elf64_Ehdr))
    {
        snprintf(err, err_cap, "cannot read ELF64 object '%.120s'", in_path);
    }
    else
    {
        Elf64_Ehdr ehdr;
        memcpy(&ehdr, raw, sizeof(ehdr));
        const bool valid_hdr = memcmp(ehdr.e_ident, ELFMAG, SELFMAG) == 0 && ehdr.e_ident[EI_CLASS] == ELFCLASS64 &&
                               ehdr.e_ident[EI_DATA] == ELFDATA2LSB && ehdr.e_type == ET_REL && ehdr.e_shnum > 0u &&
                               ehdr.e_shentsize == sizeof(Elf64_Shdr) && ehdr.e_shstrndx != 0u &&
                               ehdr.e_shstrndx < ehdr.e_shnum && ehdr.e_shoff <= in_len &&
                               (uint64_t)ehdr.e_shnum * sizeof(Elf64_Shdr) <= in_len - ehdr.e_shoff;
        if (!valid_hdr)
        {
            snprintf(err, err_cap, "'%.120s' is not a valid ELF64 relocatable object", in_path);
        }
        else
        {
            const uint32_t shnum = ehdr.e_shnum;
            const uint32_t shstr_idx = ehdr.e_shstrndx;
            Elf64_Shdr* const shdrs = (Elf64_Shdr*)malloc((size_t)shnum * sizeof(Elf64_Shdr));
            uint32_t symtab_idx = 0u;
            uint32_t symstr_idx = 0u;
            bool step_ok = shdrs != NULL;
            if (step_ok)
            {
                memcpy(shdrs, raw + ehdr.e_shoff, (size_t)shnum * sizeof(Elf64_Shdr));
                for (uint32_t i = 1u; i < shnum; i += 1u)
                {
                    if (shdrs[i].sh_type == SHT_SYMTAB)
                    {
                        symtab_idx = i;
                        symstr_idx = shdrs[i].sh_link;
                    }
                }
                const bool valid_str = shdrs[shstr_idx].sh_type == SHT_STRTAB &&
                                       shdrs[shstr_idx].sh_offset <= in_len &&
                                       shdrs[shstr_idx].sh_size <= in_len - shdrs[shstr_idx].sh_offset &&
                                       symtab_idx != 0u && symstr_idx != 0u && symstr_idx < shnum &&
                                       shdrs[symtab_idx].sh_offset <= in_len &&
                                       shdrs[symtab_idx].sh_size <= in_len - shdrs[symtab_idx].sh_offset &&
                                       shdrs[symstr_idx].sh_type == SHT_STRTAB &&
                                       shdrs[symstr_idx].sh_offset <= in_len &&
                                       shdrs[symstr_idx].sh_size <= in_len - shdrs[symstr_idx].sh_offset;
                if (!valid_str)
                {
                    snprintf(err, err_cap, "'%.120s' has invalid symtab/strtab/shstrtab", in_path);
                    step_ok = false;
                }
            }
            if (step_ok)
            {
                const bool shared_str = symstr_idx == shstr_idx;
                WfDbgObjBuf* const str_dst = shared_str ? &new_shstr : &new_str;
                const char* const old_shstr = (const char*)(raw + shdrs[shstr_idx].sh_offset);
                const size_t old_shstr_sz = (size_t)shdrs[shstr_idx].sh_size;
                uint32_t nul_off = 0u;
                step_ok = wf_dbg_obj_buf_str(&new_shstr, "", &nul_off);
                for (uint32_t i = 1u; step_ok && i < shnum; i += 1u)
                {
                    if (shdrs[i].sh_name >= old_shstr_sz)
                    {
                        step_ok = false;
                    }
                    else
                    {
                        const char* const old_name = old_shstr + shdrs[i].sh_name;
                        char renamed[512];
                        const bool changed = wf_dbg_obj_rename_section_name(old_name, renamed, sizeof(renamed));
                        uint32_t off = 0u;
                        step_ok = wf_dbg_obj_buf_str(&new_shstr, changed ? renamed : old_name, &off);
                        shdrs[i].sh_name = off;
                        if (changed && strncmp(old_name, ".rodata", 7u) == 0)
                        {
                            shdrs[i].sh_flags &= ~(uint64_t)(SHF_MERGE | SHF_STRINGS);
                            shdrs[i].sh_entsize = 0u;
                        }
                    }
                }
                const char* const old_str = (const char*)(raw + shdrs[symstr_idx].sh_offset);
                const size_t old_str_sz = (size_t)shdrs[symstr_idx].sh_size;
                const uint32_t sym_count = (uint32_t)(shdrs[symtab_idx].sh_size / sizeof(Elf64_Sym));
                if (!shared_str)
                {
                    step_ok = step_ok && wf_dbg_obj_buf_str(&new_str, "", &nul_off);
                }
                const size_t shstr_off = (in_len + 7u) & ~(size_t)7u;
                size_t str_off = 0u;
                size_t new_shoff = 0u;
                size_t out_len = 0u;
                Elf64_Sym* const syms = step_ok ? (Elf64_Sym*)malloc((size_t)sym_count * sizeof(Elf64_Sym)) : NULL;
                step_ok = step_ok && syms != NULL;
                if (step_ok)
                {
                    memcpy(syms, raw + shdrs[symtab_idx].sh_offset, (size_t)sym_count * sizeof(Elf64_Sym));
                    for (uint32_t k = 1u; step_ok && k < sym_count; k += 1u)
                    {
                        if (syms[k].st_name != 0u)
                        {
                            if (syms[k].st_name >= old_str_sz)
                            {
                                step_ok = false;
                            }
                            else
                            {
                                const char* const sname = old_str + syms[k].st_name;
                                uint32_t off = 0u;
                                if (wf_dbg_obj_should_prefix_sym(&syms[k], sname))
                                {
                                    off = (uint32_t)str_dst->len;
                                    step_ok = wf_dbg_obj_buf_append(str_dst, "wf_dbg_", 7u) &&
                                              wf_dbg_obj_buf_append(str_dst, sname, strlen(sname) + 1u);
                                }
                                else
                                {
                                    step_ok = wf_dbg_obj_buf_str(str_dst, sname, &off);
                                }
                                syms[k].st_name = off;
                            }
                        }
                    }
                }
                if (step_ok)
                {
                    str_off = (shstr_off + new_shstr.len + 7u) & ~(size_t)7u;
                    new_shoff = shared_str ? str_off : ((str_off + new_str.len + 7u) & ~(size_t)7u);
                    out_len = new_shoff + (size_t)shnum * sizeof(Elf64_Shdr);
                    out_img = (uint8_t*)calloc(1u, out_len);
                    if (out_img == NULL)
                    {
                        snprintf(err, err_cap, "out of memory writing '%.120s'", out_path);
                        step_ok = false;
                    }
                    else
                    {
                        memcpy(out_img, raw, in_len);
                        memcpy(out_img + shdrs[symtab_idx].sh_offset, syms, (size_t)sym_count * sizeof(Elf64_Sym));
                        memcpy(out_img + shstr_off, new_shstr.data, new_shstr.len);
                        shdrs[shstr_idx].sh_offset = (Elf64_Off)shstr_off;
                        shdrs[shstr_idx].sh_size = (Elf64_Xword)new_shstr.len;
                        if (!shared_str)
                        {
                            memcpy(out_img + str_off, new_str.data, new_str.len);
                            shdrs[symstr_idx].sh_offset = (Elf64_Off)str_off;
                            shdrs[symstr_idx].sh_size = (Elf64_Xword)new_str.len;
                        }
                        ehdr.e_shoff = (Elf64_Off)new_shoff;
                        memcpy(out_img, &ehdr, sizeof(ehdr));
                        memcpy(out_img + new_shoff, shdrs, (size_t)shnum * sizeof(Elf64_Shdr));
                        ok = wf_dbg_obj_write_all(out_path, out_img, out_len);
                        if (!ok)
                        {
                            snprintf(err, err_cap, "cannot write '%.120s': %.60s", out_path, strerror(errno));
                        }
                    }
                }
                else if (err[0] == '\0')
                {
                    snprintf(err, err_cap, "failed renaming symbols/sections in '%.120s'", in_path);
                }
                free(syms);
            }
            free(shdrs);
        }
    }
    free(out_img);
    free(new_shstr.data);
    free(new_str.data);
    free(raw);
    return ok;
}
