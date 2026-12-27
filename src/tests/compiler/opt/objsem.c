// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Whether two x86-64 objects hold the same code, however each instruction is encoded (#5525 Opt-10.1): what decides that an
// encoder arm of bake-off B4 is right. llvm-objdump decodes the instructions and llvm-readobj the relocations, so nothing
// here shares a table with an encoder. Each function becomes a text with one line per instruction, in which
//   - every reference is where it points, not how it gets there: a branch, call or RIP-relative operand is a function and
//     the ordinal of an instruction in it, or a symbol or section and an offset, whether the encoder resolved it or left a
//     relocation, and after the bytes between a relocated field and its instruction's end are counted;
//   - padding is gone, so that ordinals do not move with it, and nothing else that has an effect is: xchg %eax, %eax is
//     not a no-op, and xor %eax, %eax, which sets the flags, is not mov $0, %eax;
//   - a constant is its value at the operation's width, and the encodings of one operation read alike: moves of a constant
//     to a 64-bit register, shifts by one, exchanges of two registers, and vector instructions whose name has the size of a
//     lane only for a mask, in EVEX, when there is no mask.
// The jump tables that both paths put in .text are data, compared by the instructions they name. The other sections
// are compared byte for byte, their relocations by what they refer to, and so are the symbols that a linker sees.
// .eh_frame and debug information, which follow from the code, are left out.
// tests/compiler/opt/corpus.c and tests/compiler/opt/x86_64/enc.c include it, and tests/compiler/objcheck.c, which uses
// the decoder alone.
#pragma once

#include <elf.h>
#include <errno.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "corpus.h"

typedef struct WfObjInsn WfObjInsn;
struct WfObjInsn
{
    uint64_t addr;
    const char* mnemonic;
    const char* operands;
    uint32_t size;
    uint32_t ordinal; // among its function's instructions; padding has the next instruction's
    uint32_t rel_first;
    uint8_t rel_count;
    bool padding;
    bool lock;
    bool rep; // rep, repe or repne
};

typedef struct WfObjFunc WfObjFunc;
struct WfObjFunc
{
    const char* name;
    uint64_t start;
    uint64_t end;
    uint32_t insn_first;
    uint32_t insn_end;
    uint32_t insn_count; // without padding
    uint32_t text_at;
};

typedef struct WfObjRel WfObjRel;
struct WfObjRel
{
    uint32_t section; // the one it applies to
    uint32_t sym;
    uint64_t offset;
    int64_t addend;
    const char* type;
};

// A jump table in .text: entry K, at START + 4 * K, is its target's distance from its own end, or FROM_START from the table's
// start.
typedef struct WfObjTable WfObjTable;
struct WfObjTable
{
    uint64_t start;
    uint32_t entries;
    bool from_start;
};

typedef struct WfObj WfObj;
struct WfObj
{
    uint8_t* file;
    char* decoded; // llvm-objdump's output, into which the instructions point, and llvm-readobj's
    char* relocs;
    const Elf64_Shdr* sections;
    const Elf64_Sym* syms;
    const char* section_names;
    const char* sym_names;
    uint64_t file_bytes;
    uint32_t section_count;
    uint32_t sym_count;
    uint32_t text_section;
    WfCorpusVec insns;
    WfCorpusVec funcs; // by address until the end, then by name
    WfCorpusVec rels;
    WfCorpusVec tables;
    WfCorpusVec text; // the functions' texts, each terminated, then the data's
    uint32_t data_text_at;
    uint32_t branches;
    uint32_t text_relocs;
    uint32_t data_refs;
    char error[256];
};

static void wf_obj_fail(WfObj* o, const char* format, ...)
{
    if (o->error[0] == '\0')
    {
        va_list args;
        va_start(args, format);
        (void)vsnprintf(o->error, sizeof(o->error), format, args);
        va_end(args);
    }
}

static void wf_obj_print(WfObj* o, const char* format, ...)
{
    char buf[512];
    va_list args;
    va_start(args, format);
    const int len = vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);
    char* const dst = len >= 0 && (size_t)len < sizeof(buf) ? (char*)wf_corpus_vec_add(&o->text, (uint32_t)len, 1u) : NULL;
    if (dst != NULL)
    {
        memcpy(dst, buf, (size_t)len);
    }
    else
    {
        wf_obj_fail(o, "a line is too long, or out of memory");
    }
}

// What ARGV prints on its standard output, terminated, when it exits with 0. INPUT, if any, is its standard input. The
// output goes to a file in memory: llvm-objdump writes 4 KB at a time, and 54 MB of it took 3.4 s through a pipe and 0.7 s this way.
static char* wf_obj_run(char* const argv[], const void* input, uint64_t input_bytes)
{
    char* text = NULL;
    const int out_fd = memfd_create("output", 0u);
    const int in_fd = input != NULL ? memfd_create("input", 0u) : -1;
    bool ok = out_fd >= 0 && (input == NULL || (in_fd >= 0 && write(in_fd, input, input_bytes) == (ssize_t)input_bytes && lseek(in_fd, 0, SEEK_SET) == 0));
    if (ok)
    {
        const pid_t pid = fork();
        if (pid == 0)
        {
            (void)dup2(out_fd, STDOUT_FILENO);
            if (in_fd >= 0)
            {
                (void)dup2(in_fd, STDIN_FILENO);
            }
            (void)execvp(argv[0], argv);
            _exit(127);
        }
        int status = -1;
        while (pid > 0 && waitpid(pid, &status, 0) < 0 && errno == EINTR)
        {
        }
        ok = pid > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    const off_t bytes = ok ? lseek(out_fd, 0, SEEK_END) : -1;
    text = bytes >= 0 ? (char*)malloc((size_t)bytes + 1u) : NULL;
    off_t got = 0;
    for (ssize_t n = 1; text != NULL && got < bytes && n > 0; got += n > 0 ? n : 0)
    {
        n = pread(out_fd, text + got, (size_t)(bytes - got), got);
    }
    if (text != NULL && got == bytes)
    {
        text[bytes] = '\0';
    }
    else
    {
        free(text);
        text = NULL;
    }
    if (in_fd >= 0)
    {
        (void)close(in_fd);
    }
    if (out_fd >= 0)
    {
        (void)close(out_fd);
    }
    return text;
}

// ---------------------------------------------------------------------------
// ELF
// ---------------------------------------------------------------------------

static const char* wf_obj_section_name(const WfObj* o, uint32_t section)
{
    return section < o->section_count ? o->section_names + o->sections[section].sh_name : "?";
}

static int wf_obj_by_addr(const void* a, const void* b)
{
    const WfObjFunc* const fa = (const WfObjFunc*)a;
    const WfObjFunc* const fb = (const WfObjFunc*)b;
    return fa->start != fb->start ? (fa->start < fb->start ? -1 : 1) : strcmp(fa->name, fb->name);
}

// Functions with one name, which local ones may have, stay in the order of their addresses.
static int wf_obj_by_name(const void* a, const void* b)
{
    const int c = strcmp(((const WfObjFunc*)a)->name, ((const WfObjFunc*)b)->name);
    return c != 0 ? c : wf_obj_by_addr(a, b);
}

static void wf_obj_read_elf(WfObj* o)
{
    const Elf64_Ehdr* const eh = (const Elf64_Ehdr*)(const void*)o->file;
    if (o->file_bytes < sizeof(*eh) || memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_ident[EI_CLASS] != ELFCLASS64 ||
        eh->e_machine != EM_X86_64 || eh->e_type != ET_REL || eh->e_shoff > o->file_bytes || eh->e_shoff % 8u != 0u ||
        (uint64_t)eh->e_shnum * sizeof(Elf64_Shdr) > o->file_bytes - eh->e_shoff || eh->e_shstrndx >= eh->e_shnum)
    {
        wf_obj_fail(o, "not an x86-64 ELF relocatable object");
    }
    else
    {
        o->sections = (const Elf64_Shdr*)(const void*)(o->file + eh->e_shoff);
        o->section_count = eh->e_shnum;
        uint32_t symtab = 0u;
        for (uint32_t i = 0u; i < o->section_count && o->error[0] == '\0'; i += 1u)
        {
            const Elf64_Shdr* const sh = &o->sections[i];
            const bool in_file = sh->sh_type == SHT_NOBITS || (sh->sh_offset <= o->file_bytes && sh->sh_size <= o->file_bytes - sh->sh_offset);
            const bool strings = sh->sh_type != SHT_STRTAB || (sh->sh_size != 0u && o->file[sh->sh_offset + sh->sh_size - 1u] == 0u);
            if (!in_file || !strings || sh->sh_name >= o->sections[eh->e_shstrndx].sh_size)
            {
                wf_obj_fail(o, "section %u is outside the file", i);
            }
            symtab = sh->sh_type == SHT_SYMTAB ? i : symtab;
        }
        if (o->error[0] == '\0' && (symtab == 0u || o->sections[symtab].sh_link >= o->section_count || o->sections[symtab].sh_offset % 8u != 0u))
        {
            wf_obj_fail(o, "it has no symbol table");
        }
        if (o->error[0] == '\0')
        {
            o->section_names = (const char*)o->file + o->sections[eh->e_shstrndx].sh_offset;
            o->syms = (const Elf64_Sym*)(const void*)(o->file + o->sections[symtab].sh_offset);
            o->sym_count = (uint32_t)(o->sections[symtab].sh_size / sizeof(Elf64_Sym));
            const Elf64_Shdr* const names = &o->sections[o->sections[symtab].sh_link];
            o->sym_names = (const char*)o->file + names->sh_offset;
            for (uint32_t i = 0u; i < o->section_count; i += 1u)
            {
                o->text_section = strcmp(wf_obj_section_name(o, i), ".text") == 0 ? i : o->text_section;
            }
            const uint64_t text_bytes = o->sections[o->text_section].sh_size;
            for (uint32_t i = 0u; i < o->sym_count; i += 1u)
            {
                const Elf64_Sym* const s = &o->syms[i];
                const uint32_t type = ELF64_ST_TYPE(s->st_info);
                if (s->st_name >= names->sh_size)
                {
                    wf_obj_fail(o, "symbol %u's name is outside the file", i);
                }
                else if ((type == STT_FUNC || type == STT_GNU_IFUNC) && s->st_shndx == o->text_section && s->st_value < text_bytes)
                {
                    WfObjFunc* const f = (WfObjFunc*)wf_corpus_vec_add(&o->funcs, 1u, sizeof(*f));
                    if (f != NULL)
                    {
                        *f = (WfObjFunc){ .name = o->sym_names + s->st_name, .start = s->st_value, .end = s->st_value + s->st_size };
                    }
                }
            }
            WfObjFunc* const funcs = (WfObjFunc*)o->funcs.data;
            if (o->funcs.count == 0u)
            {
                wf_obj_fail(o, "it has no functions in .text");
            }
            else
            {
                qsort(funcs, o->funcs.count, sizeof(*funcs), wf_obj_by_addr);
            }
            for (uint32_t i = 0u; i < o->funcs.count; i += 1u)
            {
                // A function without a size ends where the next one starts.
                if (funcs[i].end == funcs[i].start)
                {
                    uint32_t n = i + 1u;
                    while (n < o->funcs.count && funcs[n].start == funcs[i].start)
                    {
                        n += 1u;
                    }
                    funcs[i].end = n < o->funcs.count ? funcs[n].start : text_bytes;
                }
                if (funcs[i].end > text_bytes)
                {
                    wf_obj_fail(o, "function '%s' ends outside .text", funcs[i].name);
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Decoding
// ---------------------------------------------------------------------------

static uint32_t wf_obj_hex_digit(char c)
{
    return c >= '0' && c <= '9' ? (uint32_t)(c - '0') : c >= 'a' && c <= 'f' ? (uint32_t)(c - 'a') + 10u : 16u;
}

// The first instruction at ADDR or later.
static uint32_t wf_obj_insn_at(const WfObj* o, uint64_t addr)
{
    const WfObjInsn* const insns = (const WfObjInsn*)o->insns.data;
    uint32_t lo = 0u;
    uint32_t hi = o->insns.count;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        lo = insns[mid].addr < addr ? mid + 1u : lo;
        hi = insns[mid].addr < addr ? hi : mid;
    }
    return lo;
}

// Reads the instructions from llvm-objdump's output, O->decoded. A line is "ADDR: BYTES\tMNEMONIC\tOPERANDS".
static void wf_obj_read_listing(WfObj* o)
{
    o->insns.count = 0u;
    bool lock = false;
    bool rep = false;
    uint32_t own_line = 0u; // the lock prefix's byte, from the line before
    for (char* line = o->decoded; line != NULL && *line != '\0' && o->error[0] == '\0';)
    {
        char* const end = strchr(line, '\n');
        if (end != NULL)
        {
            *end = '\0';
        }
        const char* p = line;
        while (*p == ' ')
        {
            p += 1;
        }
        uint64_t addr = 0u;
        const char* const digits = p;
        for (; wf_obj_hex_digit(*p) < 16u; p += 1)
        {
            addr = (addr << 4) | wf_obj_hex_digit(*p);
        }
        char* const tab = strchr(line, '\t');
        if (p != digits && *p == ':' && tab != NULL)
        {
            uint32_t size = 0u;
            for (p += 1; p < tab; p += 1)
            {
                size += wf_obj_hex_digit(p[0]) < 16u && wf_obj_hex_digit(p[1]) < 16u ? 1u : 0u;
            }
            char* mnemonic = tab + 1;
            char* operands = strchr(mnemonic, '\t');
            // After an operand-size prefix, lock and rep are on the instruction's own line.
            if (operands != NULL && operands[1] == '\t')
            {
                lock = strncmp(mnemonic, "lock\t", 5u) == 0;
                rep = strncmp(mnemonic, "rep", 3u) == 0;
                mnemonic = operands + 2;
                operands = strchr(mnemonic, '\t');
            }
            if (operands != NULL)
            {
                *operands = '\0';
                operands += 1;
                char* const comment = strstr(operands, "# ");
                char* last = comment != NULL ? comment : operands + strlen(operands);
                while (last > operands && last[-1] == ' ')
                {
                    last -= 1;
                }
                *last = '\0';
            }
            // The lock prefix has a line of its own.
            if (strcmp(mnemonic, "lock") == 0)
            {
                lock = true;
                own_line = 1u;
            }
            else
            {
                WfObjInsn* const in = (WfObjInsn*)wf_corpus_vec_add(&o->insns, 1u, sizeof(*in));
                if (in != NULL)
                {
                    in->addr = addr - own_line;
                    in->size = size + own_line;
                    in->mnemonic = mnemonic;
                    in->operands = operands != NULL ? operands : "";
                    in->lock = lock;
                    in->rep = rep;
                    in->padding = !lock && strncmp(mnemonic, "nop", 3u) == 0;
                }
                lock = false;
                rep = false;
                own_line = 0u;
            }
        }
        line = end != NULL ? end + 1 : NULL;
    }
    if (o->insns.failed)
    {
        wf_obj_fail(o, "out of memory");
    }
}

#define BUSTER_OBJ_BATCH 64u // objects for one llvm-objdump

// Decodes COUNT objects, at most BUSTER_OBJ_BATCH, with one llvm-objdump, whose start costs more than most objects do. IMAGES
// are the objects with the jump tables found so far replaced by no-ops. Returns whether it works.
static bool wf_obj_decode(WfObj* const* os, const uint8_t* const* images, uint32_t count, const char* objdump)
{
    char paths[BUSTER_OBJ_BATCH][32];
    char* argv[BUSTER_OBJ_BATCH + 5u] = { (char*)objdump, "-d", "-z", "--section=.text" };
    int fds[BUSTER_OBJ_BATCH];
    bool ok = count != 0u;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        fds[i] = memfd_create("object", 0u);
        ok = ok && fds[i] >= 0 && write(fds[i], images[i], os[i]->file_bytes) == (ssize_t)os[i]->file_bytes;
        snprintf(paths[i], sizeof(paths[i]), "/proc/self/fd/%d", fds[i]);
        argv[i + 4u] = paths[i];
    }
    argv[count + 4u] = NULL;
    char* const text = ok ? wf_obj_run(argv, NULL, 0u) : NULL;
    ok = text != NULL;
    // Each object's part starts with a line "PATH:\tfile format elf64-x86-64".
    char head[64] = "";
    snprintf(head, sizeof(head), "%s:\tfile format", count != 0u ? paths[0] : "");
    char* at = ok ? strstr(text, head) : NULL;
    for (uint32_t i = 0u; i < count; i += 1u)
    {
        const bool last = i + 1u == count;
        snprintf(head, sizeof(head), "%s:\tfile format", last ? "" : paths[i + 1u]);
        char* const end = at == NULL ? NULL : last ? at + strlen(at) : strstr(at, head);
        free(os[i]->decoded);
        os[i]->decoded = end != NULL ? strndup(at, (size_t)(end - at)) : NULL;
        ok = ok && os[i]->decoded != NULL;
        at = end;
        if (fds[i] >= 0)
        {
            (void)close(fds[i]);
        }
    }
    free(text);
    return ok;
}

static void wf_obj_disassemble(WfObj* o, const char* objdump, const uint8_t* image)
{
    if (!wf_obj_decode(&o, &image, 1u, objdump))
    {
        wf_obj_fail(o, "'%s' failed", objdump);
    }
    wf_obj_read_listing(o);
}

static bool wf_obj_is(const WfObjInsn* in, const char* mnemonic, const char* operands)
{
    return strcmp(in->mnemonic, mnemonic) == 0 && strcmp(in->operands, operands) == 0;
}

static const WfObjTable* wf_obj_table_at(const WfObj* o, uint64_t start)
{
    const WfObjTable* found = NULL;
    for (uint32_t i = 0u; i < o->tables.count && found == NULL; i += 1u)
    {
        const WfObjTable* const t = &((const WfObjTable*)o->tables.data)[i];
        found = t->start == start ? t : NULL;
    }
    return found;
}

// Whether the jump IN goes through K-Emit's table (#5828), of which it then sets START:
//     cmpl $last, %index; ja default; leaq table(%rip), %t; movslq (%t,%index,4), %index; addq %t, %index; jmpq *%index
static bool wf_obj_is_emit_table(const WfObjInsn* in, uint64_t* start)
{
    const char* const table = strstr(in[-3].operands, "(%rip), ");
    const char* const index = in->operands + 1;
    char load[64] = "";
    char add[64] = "";
    if (table != NULL && in->operands[0] == '*' && strlen(table) < 16u && strlen(index) < 16u)
    {
        snprintf(load, sizeof(load), "(%s,%s,4), %s", table + 8, index, index);
        snprintf(add, sizeof(add), "%s, %s", table + 8, index);
        *start = in[-3].addr + in[-3].size + (uint64_t)strtoll(in[-3].operands, NULL, 16);
    }
    return load[0] != '\0' && strcmp(in->mnemonic, "jmpq") == 0 && strcmp(in[-3].mnemonic, "leaq") == 0 &&
           wf_obj_is(in - 2, "movslq", load) && wf_obj_is(in - 1, "addq", add);
}

// The jump tables: K-Emit's, and those of wf_emit_switch_table_cold, where the index's largest value is compared, then
//     ja default; leaq table+4(%rip), %r11; leaq (%r11,%rax,4), %r11; movslq -4(%r11), %rax; addq %r11, %rax; jmpq *%rax
// The entries follow the jump. Returns how many it had not found before, whose bytes it makes no-ops in IMAGE.
static uint32_t wf_obj_find_tables(WfObj* o, uint8_t* image)
{
    const WfObjInsn* const insns = (const WfObjInsn*)o->insns.data;
    const Elf64_Shdr* const text = &o->sections[o->text_section];
    uint32_t added = 0u;
    for (uint32_t i = 6u; i < o->insns.count; i += 1u)
    {
        const WfObjInsn* const in = &insns[i];
        const bool lower = wf_obj_is(in, "jmpq", "*%rax") && wf_obj_is(in - 1, "addq", "%r11, %rax") && wf_obj_is(in - 2, "movslq", "-0x4(%r11), %rax") &&
                           wf_obj_is(in - 3, "leaq", "(%r11,%rax,4), %r11") && strcmp(in[-4].mnemonic, "leaq") == 0;
        uint64_t named = 0u; // the table's start as the code has it
        const bool emit = !lower && wf_obj_is_emit_table(in, &named);
        const WfObjInsn* const compare = lower ? in - 6 : in - 5;
        if ((lower || emit) && (strcmp(compare->mnemonic, "cmpl") == 0 || strcmp(compare->mnemonic, "cmpq") == 0))
        {
            const uint64_t start = in->addr + in->size;
            named = lower ? in[-4].addr + in[-4].size + (uint64_t)strtoll(in[-4].operands, NULL, 16) - 4u : named;
            const uint64_t entries = compare->operands[0] == '$' ? (uint64_t)strtoll(compare->operands + 1, NULL, 16) + 1u : 0u;
            if (named == start && start <= text->sh_size && entries != 0u && entries <= (text->sh_size - start) / 4u &&
                wf_obj_table_at(o, start) == NULL)
            {
                WfObjTable* const t = (WfObjTable*)wf_corpus_vec_add(&o->tables, 1u, sizeof(*t));
                if (t != NULL)
                {
                    *t = (WfObjTable){ .start = start, .entries = (uint32_t)entries, .from_start = emit };
                }
                memset(image + text->sh_offset + start, 0x90, entries * 4u);
                added += 1u;
            }
        }
    }
    return added;
}

// Where entry E of table T leads.
static uint64_t wf_obj_table_target(const WfObj* o, const WfObjTable* t, uint32_t e)
{
    int32_t distance;
    const uint64_t at = t->start + (uint64_t)e * 4u;
    memcpy(&distance, o->file + o->sections[o->text_section].sh_offset + at, 4u);
    return (t->from_start ? t->start : at + 4u) + (uint64_t)(int64_t)distance;
}

// ---------------------------------------------------------------------------
// Relocations
// ---------------------------------------------------------------------------

static int wf_obj_by_offset(const void* a, const void* b)
{
    const WfObjRel* const ra = (const WfObjRel*)a;
    const WfObjRel* const rb = (const WfObjRel*)b;
    return ra->section != rb->section ? (ra->section < rb->section ? -1 : 1)
           : ra->offset != rb->offset ? (ra->offset < rb->offset ? -1 : 1)
                                      : 0;
}

// llvm-readobj --expand-relocs prints "Section (N) NAME {", then "Offset:", "Type:", "Symbol: NAME (INDEX)" and "Addend:".
static void wf_obj_read_relocs(WfObj* o, const char* readobj, const char* path)
{
    char* const argv[] = { (char*)readobj, "-r", "--expand-relocs", (char*)path, NULL };
    o->relocs = wf_obj_run(argv, NULL, 0u);
    if (o->relocs == NULL)
    {
        wf_obj_fail(o, "'%s' failed", readobj);
    }
    uint64_t expected = 0u;
    for (uint32_t i = 0u; i < o->section_count; i += 1u)
    {
        expected += o->sections[i].sh_type == SHT_RELA ? o->sections[i].sh_size / sizeof(Elf64_Rela) : 0u;
    }
    uint32_t section = 0u;
    WfObjRel* rel = NULL;
    for (char* line = o->relocs; line != NULL && *line != '\0' && o->error[0] == '\0';)
    {
        char* const end = strchr(line, '\n');
        if (end != NULL)
        {
            *end = '\0';
        }
        line += strspn(line, " ");
        if (strncmp(line, "Section (", 9u) == 0)
        {
            const uint32_t rela = (uint32_t)strtoul(line + 9, NULL, 10);
            section = rela < o->section_count ? o->sections[rela].sh_info : 0u;
        }
        else if (strncmp(line, "Offset: ", 8u) == 0)
        {
            rel = (WfObjRel*)wf_corpus_vec_add(&o->rels, 1u, sizeof(*rel));
            if (rel != NULL)
            {
                rel->section = section;
                rel->offset = strtoull(line + 8, NULL, 16);
            }
        }
        else if (strncmp(line, "Type: ", 6u) == 0 && rel != NULL)
        {
            rel->type = line + 6;
            line[6u + strcspn(line + 6, " ")] = '\0';
        }
        else if (strncmp(line, "Symbol: ", 8u) == 0 && rel != NULL)
        {
            const char* const index = strrchr(line, '(');
            rel->sym = index != NULL ? (uint32_t)strtoul(index + 1, NULL, 10) : 0u;
        }
        else if (strncmp(line, "Addend: ", 8u) == 0 && rel != NULL)
        {
            rel->addend = (int64_t)strtoull(line + 8, NULL, 16);
        }
        line = end != NULL ? end + 1 : NULL;
    }
    WfObjRel* const rels = (WfObjRel*)o->rels.data;
    if (o->error[0] == '\0' && o->rels.count != expected)
    {
        wf_obj_fail(o, "llvm-readobj shows %u relocations of the object's %llu", o->rels.count, (unsigned long long)expected);
    }
    for (uint32_t i = 0u; i < o->rels.count && o->error[0] == '\0'; i += 1u)
    {
        if (rels[i].type == NULL || rels[i].sym == 0u || rels[i].sym >= o->sym_count || rels[i].section == 0u ||
            rels[i].section >= o->section_count)
        {
            wf_obj_fail(o, "relocation %u has no type, symbol or section", i);
        }
    }
    if (o->rels.count != 0u)
    {
        qsort(rels, o->rels.count, sizeof(*rels), wf_obj_by_offset);
    }
}

// Whether the relocated field holds a distance from itself.
static bool wf_obj_rel_is_pcrel(const char* type)
{
    static const char* const types[] = { "PC8", "PC16", "PC32", "PC64", "PLT32", "GOTTPOFF", "TLSGD", "TLSLD", "GOTPC32_TLSDESC" };
    const char* const name = type + 9; // after "R_X86_64_"
    bool pcrel = strstr(name, "GOTPCREL") != NULL;
    for (uint32_t i = 0u; i < sizeof(types) / sizeof(types[0]); i += 1u)
    {
        pcrel = pcrel || strcmp(name, types[i]) == 0;
    }
    return pcrel;
}

// ---------------------------------------------------------------------------
// The functions' texts
// ---------------------------------------------------------------------------

// The function whose bytes include ADDR, or which ends there when no other does.
static const WfObjFunc* wf_obj_func_at(const WfObj* o, uint64_t addr)
{
    const WfObjFunc* const funcs = (const WfObjFunc*)o->funcs.data;
    uint32_t lo = 0u;
    uint32_t hi = o->funcs.count;
    while (lo < hi)
    {
        const uint32_t mid = lo + (hi - lo) / 2u;
        lo = funcs[mid].start <= addr ? mid + 1u : lo;
        hi = funcs[mid].start <= addr ? hi : mid;
    }
    const WfObjFunc* f = lo != 0u ? &funcs[lo - 1u] : NULL;
    // The first of the names at one address.
    while (f != NULL && f != funcs && f[-1].start == f->start)
    {
        f -= 1;
    }
    return f != NULL && addr <= f->end ? f : NULL;
}

// Writes where the .text address ADDR is: a function and the ordinal of an instruction in it. Only a data reference, which
// JUMP says it is not, may be to a byte inside the instruction.
static void wf_obj_name_text(WfObj* o, uint64_t addr, bool jump, char* out, size_t cap)
{
    const WfObjFunc* const f = wf_obj_func_at(o, addr);
    const WfObjInsn* const insns = (const WfObjInsn*)o->insns.data;
    uint32_t i = f != NULL ? wf_obj_insn_at(o, addr) : 0u;
    i -= f != NULL && addr < f->end && (i >= f->insn_end || insns[i].addr != addr) ? 1u : 0u;
    const uint64_t inside = f != NULL && addr < f->end ? addr - insns[i].addr : 0u;
    if (f == NULL || (jump && inside != 0u))
    {
        wf_obj_fail(o, "a reference to .text+0x%llx is not to an instruction of a function", (unsigned long long)addr);
        out[0] = '\0';
    }
    else if (inside != 0u)
    {
        snprintf(out, cap, "%s@%u+%llu", f->name, insns[i].ordinal, (unsigned long long)inside);
    }
    else
    {
        snprintf(out, cap, "%s@%u", f->name, addr == f->end ? f->insn_count : insns[i].ordinal);
    }
}

// Writes what REL refers to. END is the end of the instruction it is in, from which the processor counts a distance, or 0.
static void wf_obj_name_rel(WfObj* o, const WfObjRel* rel, uint64_t end, bool jump, char* out, size_t cap)
{
    const Elf64_Sym* const s = &o->syms[rel->sym];
    const bool pcrel = end != 0u && wf_obj_rel_is_pcrel(rel->type);
    const int64_t offset = rel->addend + (pcrel ? (int64_t)(end - rel->offset) : 0);
    // Which relocation a linker relaxes says nothing about the code; a call to a local function needs no PLT.
    const bool local = ELF64_ST_BIND(s->st_info) == STB_LOCAL && s->st_shndx != SHN_UNDEF && s->st_shndx < o->section_count;
    const char* const type = strstr(rel->type, "GOTPCREL") != NULL                    ? "R_X86_64_GOTPCREL"
                             : local && strcmp(rel->type, "R_X86_64_PLT32") == 0 ? "R_X86_64_PC32"
                                                                                      : rel->type;
    char target[320];
    if (local && s->st_shndx == o->text_section)
    {
        wf_obj_name_text(o, s->st_value + (uint64_t)offset, jump, target, sizeof(target));
    }
    else if (local)
    {
        snprintf(target, sizeof(target), "%s+%lld", wf_obj_section_name(o, s->st_shndx), (long long)((int64_t)s->st_value + offset));
    }
    else
    {
        snprintf(target, sizeof(target), "%s+%lld", o->sym_names + s->st_name, (long long)offset);
    }
    snprintf(out, cap, "{%s %s}", type, target);
}

// The name of the 64-bit register that the 32-bit one %NAME is half of.
static void wf_obj_wide_reg(const char* name, char out[8])
{
    snprintf(out, 8u, "%s%.4s", name[0] == 'e' ? "r" : "", name[0] == 'e' ? name + 1 : name);
    char* const d = strchr(out, 'd');
    if (d != NULL && d[1] == '\0' && out[0] == 'r' && out[1] >= '0' && out[1] <= '9')
    {
        *d = '\0';
    }
}

// Whether the operand at TEXT is a vector register.
static bool wf_obj_is_vector(const char* text)
{
    return text[0] == '%' && (text[1] == 'x' || text[1] == 'y' || text[1] == 'z') && strncmp(text + 2, "mm", 2u) == 0;
}

// The name in VEX of an EVEX instruction that neither masks a lane nor repeats an element, or MNEMONIC. A move between
// registers may be the aligned or the unaligned one. An operand in memory may be an address without parentheses.
static const char* wf_obj_vex_name(const char* mnemonic, const char* operands)
{
    static const char* const names[][2] = {
        { "vpandd", "vpand" },          { "vpandq", "vpand" },          { "vpandnd", "vpandn" },
        { "vpandnq", "vpandn" },        { "vpord", "vpor" },            { "vporq", "vpor" },
        { "vpxord", "vpxor" },          { "vpxorq", "vpxor" },          { "vmovdqa32", "vmovdqa" },
        { "vmovdqa64", "vmovdqa" },     { "vmovdqu8", "vmovdqu" },      { "vmovdqu16", "vmovdqu" },
        { "vmovdqu32", "vmovdqu" },     { "vmovdqu64", "vmovdqu" },     { "vextracti32x4", "vextracti128" },
        { "vinserti32x4", "vinserti128" },
    };
    const char* name = mnemonic;
    if (mnemonic[0] == 'v' && strchr(operands, '{') == NULL)
    {
        for (uint32_t i = 0u; i < sizeof(names) / sizeof(names[0]); i += 1u)
        {
            name = strcmp(mnemonic, names[i][0]) == 0 ? names[i][1] : name;
        }
        const char* const second = strstr(operands, ", ");
        const bool registers = second != NULL && wf_obj_is_vector(operands) && wf_obj_is_vector(second + 2);
        name = strcmp(name, "vmovdqu") == 0 && registers ? "vmovdqa" : name;
    }
    return name;
}

// Writes the instruction's line, its operands' constants reduced to the operation's width and its references resolved.
static void wf_obj_print_insn(WfObj* o, const WfObjInsn* in)
{
    const uint64_t end = in->addr + in->size;
    const WfObjRel* const rels = (const WfObjRel*)o->rels.data + in->rel_first;
    const char* mnemonic = wf_obj_vex_name(in->mnemonic, in->operands);
    const char* ops = in->operands;
    const size_t mlen = strlen(mnemonic);
    const char suffix = mlen != 0u ? mnemonic[mlen - 1u] : '\0';
    char constant[32] = "";
    char wide[8];
    char ref[352] = "";
    // xchg's two registers are interchangeable, and its short form with %rax names %rax last.
    const char* const second = strncmp(mnemonic, "xchg", 4u) == 0 && strchr(ops, '(') == NULL ? strstr(ops, ", ") : NULL;
    if (second != NULL && strcmp(ops, second + 2) > 0)
    {
        snprintf(ref, sizeof(ref), "%s, %.*s", second + 2, (int)(second - ops), ops);
        ops = ref;
    }
    else if (ops[0] == '$')
    {
        char* rest = NULL;
        uint64_t value = ops[1] == '-' ? 0u - strtoull(ops + 2, &rest, 16) : strtoull(ops + 1, &rest, 16);
        const bool mov32 = strcmp(mnemonic, "movl") == 0 && strncmp(rest, ", %", 3u) == 0;
        value &= suffix == 'b' ? UINT64_C(0xff) : suffix == 'w' ? UINT64_C(0xffff) : suffix == 'l' ? UINT64_C(0xffffffff) : UINT64_MAX;
        snprintf(constant, sizeof(constant), "$0x%llx", (unsigned long long)value);
        ops = rest;
        // movl $C, %eax, movq $C, %rax and movabsq $C, %rax are one operation when they leave the same 64 bits.
        if (mov32 && in->rel_count == 0u)
        {
            wf_obj_wide_reg(ops + 3, wide);
            snprintf(ref, sizeof(ref), ", %%%s", wide);
            ops = ref;
            mnemonic = "movq";
        }
        else if (strcmp(mnemonic, "movabsq") == 0 && in->rel_count == 0u)
        {
            mnemonic = "movq";
        }
    }
    else if (strncmp(ops, "%cl, ", 5u) != 0 && mlen == 4u &&
             (strncmp(mnemonic, "shl", 3u) == 0 || strncmp(mnemonic, "shr", 3u) == 0 || strncmp(mnemonic, "sar", 3u) == 0 ||
              strncmp(mnemonic, "rol", 3u) == 0 || strncmp(mnemonic, "ror", 3u) == 0))
    {
        snprintf(constant, sizeof(constant), "$0x1, ");
    }

    const bool branch = (mnemonic[0] == 'j' || strncmp(mnemonic, "call", 4u) == 0 || strncmp(mnemonic, "loop", 4u) == 0) && ops[0] != '*';
    const char* const rip = strstr(ops, "(%rip)");
    uint32_t used = 0u;
    if (branch || rip != NULL)
    {
        // The operand is the reference: the relocation's, or the address that the resolved distance gives.
        char target[320];
        if (in->rel_count != 0u && wf_obj_rel_is_pcrel(rels[0].type))
        {
            wf_obj_name_rel(o, &rels[0], end, branch, ref, sizeof(ref));
            used = 1u;
        }
        else
        {
            const char* const start = rip != NULL ? (strstr(ops, "0x") != NULL && strstr(ops, "0x") < rip ? strstr(ops, "0x") : rip) : ops;
            const bool negative = start > ops && start[-1] == '-';
            const uint64_t value = strtoull(start, NULL, 16);
            wf_obj_name_text(o, rip == NULL ? value : negative ? end - value : end + value, branch, target, sizeof(target));
            snprintf(ref, sizeof(ref), "{R_X86_64_PC32 %s}", target);
        }
        const char* const from = rip == NULL ? ops : rip;
        const char* head = from;
        while (rip != NULL && head > ops && (wf_obj_hex_digit(head[-1]) < 16u || head[-1] == 'x' || head[-1] == '-'))
        {
            head -= 1;
        }
        wf_obj_print(o, "%s%s %s%.*s%s%s", in->lock ? "lock " : "", mnemonic, constant, (int)(head - ops), ops, ref, rip != NULL ? rip + 6 : "");
        o->branches += branch ? 1u : 0u;
    }
    else
    {
        wf_obj_print(o, "%s%s %s%s", in->lock ? "lock " : "", mnemonic, constant, ops);
    }
    // The other relocated fields, a displacement before a constant.
    for (uint32_t r = used; r < in->rel_count; r += 1u)
    {
        char other[352];
        wf_obj_name_rel(o, &rels[r], end, false, other, sizeof(other));
        wf_obj_print(o, " %s", other);
    }
    wf_obj_print(o, "\n");
}

static void wf_obj_check_padding(WfObj* o, uint32_t from, uint32_t to)
{
    const WfObjInsn* const insns = (const WfObjInsn*)o->insns.data;
    for (uint32_t i = from; i < to && o->error[0] == '\0'; i += 1u)
    {
        if (!insns[i].padding && !wf_obj_is(&insns[i], "int3", "") && !wf_obj_is(&insns[i], "addb", "%al, (%rax)"))
        {
            wf_obj_fail(o, "there is code outside the functions at .text+0x%llx", (unsigned long long)insns[i].addr);
        }
    }
}

// Checks that the functions are decoded from start to end, numbers their instructions and gives them their relocations.
static void wf_obj_number(WfObj* o)
{
    WfObjInsn* const insns = (WfObjInsn*)o->insns.data;
    WfObjFunc* const funcs = (WfObjFunc*)o->funcs.data;
    const WfObjRel* const rels = (const WfObjRel*)o->rels.data;
    uint32_t r = 0u;
    while (r < o->rels.count && rels[r].section < o->text_section)
    {
        r += 1u;
    }
    for (uint32_t i = 0u; i < o->insns.count; i += 1u)
    {
        insns[i].rel_first = r;
        while (r < o->rels.count && rels[r].section == o->text_section && rels[r].offset < insns[i].addr + insns[i].size)
        {
            insns[i].rel_count += 1u;
            o->text_relocs += 1u;
            r += 1u;
        }
    }
    if (r < o->rels.count && rels[r].section == o->text_section)
    {
        wf_obj_fail(o, "a relocation at .text+0x%llx is not in an instruction", (unsigned long long)rels[r].offset);
    }
    uint32_t seen = 0u; // the instructions before this one are in functions, or padding
    for (uint32_t k = 0u; k < o->funcs.count && o->error[0] == '\0'; k += 1u)
    {
        WfObjFunc* const f = &funcs[k];
        f->insn_first = wf_obj_insn_at(o, f->start);
        f->insn_end = wf_obj_insn_at(o, f->end);
        wf_obj_check_padding(o, seen, f->insn_first);
        uint64_t at = f->start;
        for (uint32_t i = f->insn_first; i < f->insn_end && o->error[0] == '\0'; i += 1u)
        {
            WfObjInsn* const in = &insns[i];
            if (in->addr != at || in->mnemonic[0] == '<' || (in->padding && in->rel_count != 0u))
            {
                wf_obj_fail(o, "'%s' has bytes that are no instruction at .text+0x%llx", f->name, (unsigned long long)at);
            }
            at = in->addr + in->size;
            in->ordinal = f->insn_count;
            f->insn_count += in->padding ? 0u : 1u;
        }
        if (at != f->end)
        {
            wf_obj_fail(o, "'%s' does not end with an instruction", f->name);
        }
        seen = f->insn_end > seen ? f->insn_end : seen;
    }
    wf_obj_check_padding(o, seen, o->insns.count);
}

static void wf_obj_print_func(WfObj* o, WfObjFunc* f)
{
    const WfObjInsn* const insns = (const WfObjInsn*)o->insns.data;
    f->text_at = o->text.count;
    for (uint32_t i = f->insn_first; i < f->insn_end && o->error[0] == '\0'; i += 1u)
    {
        if (!insns[i].padding)
        {
            wf_obj_print_insn(o, &insns[i]);
            const WfObjTable* const t = strcmp(insns[i].mnemonic, "jmpq") == 0 ? wf_obj_table_at(o, insns[i].addr + insns[i].size) : NULL;
            for (uint32_t e = 0u; t != NULL && e < t->entries && o->error[0] == '\0'; e += 1u)
            {
                char target[320];
                wf_obj_name_text(o, wf_obj_table_target(o, t, e), true, target, sizeof(target));
                wf_obj_print(o, " [%s]\n", target);
            }
        }
    }
    (void)wf_corpus_vec_add(&o->text, 1u, 1u);
}

static bool wf_obj_is_data(const WfObj* o, uint32_t section)
{
    const char* const name = wf_obj_section_name(o, section);
    return section != o->text_section && section < o->section_count && (o->sections[section].sh_flags & SHF_ALLOC) != 0u &&
           strcmp(name, ".eh_frame") != 0;
}

static int wf_obj_by_line(const void* a, const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

// All but the code: the other sections that are loaded, by content, what their relocations refer to, and the symbols that
// other objects can see. Sorted, since none of them has an order that matters.
static void wf_obj_print_data(WfObj* o)
{
    const WfObjRel* const rels = (const WfObjRel*)o->rels.data;
    char target[352];
    WfObj lines = { 0 };
    for (uint32_t i = 1u; i < o->section_count; i += 1u)
    {
        const Elf64_Shdr* const sh = &o->sections[i];
        if (wf_obj_is_data(o, i) && sh->sh_size != 0u)
        {
            const uint32_t crc = sh->sh_type != SHT_NOBITS ? wf_corpus_crc32c(0u, o->file + sh->sh_offset, sh->sh_size) : 0u;
            wf_obj_print(&lines, "%s: %llu bytes, type %u, flags %llu, CRC32C %08x\n", wf_obj_section_name(o, i),
                         (unsigned long long)sh->sh_size, sh->sh_type, (unsigned long long)sh->sh_flags, crc);
        }
    }
    for (uint32_t i = 0u; i < o->rels.count && o->error[0] == '\0'; i += 1u)
    {
        if (wf_obj_is_data(o, rels[i].section))
        {
            wf_obj_name_rel(o, &rels[i], 0u, true, target, sizeof(target));
            wf_obj_print(&lines, "%s+%08llx %s\n", wf_obj_section_name(o, rels[i].section), (unsigned long long)rels[i].offset, target);
            o->data_refs += 1u;
        }
    }
    for (uint32_t i = 1u; i < o->sym_count && o->error[0] == '\0'; i += 1u)
    {
        const Elf64_Sym* const s = &o->syms[i];
        if (ELF64_ST_BIND(s->st_info) != STB_LOCAL && s->st_shndx != SHN_UNDEF)
        {
            const bool code = s->st_shndx == o->text_section;
            if (code)
            {
                wf_obj_name_text(o, s->st_value, true, target, sizeof(target));
            }
            else
            {
                snprintf(target, sizeof(target), "%s+%llu, %llu bytes", s->st_shndx < o->section_count ? wf_obj_section_name(o, s->st_shndx) : "absolute or common",
                         (unsigned long long)s->st_value, (unsigned long long)s->st_size);
            }
            wf_obj_print(&lines, "symbol %s, bind %u, type %u, other %u: %s\n", o->sym_names + s->st_name, ELF64_ST_BIND(s->st_info),
                         ELF64_ST_TYPE(s->st_info), s->st_other, target);
        }
    }
    (void)wf_corpus_vec_add(&lines.text, 1u, 1u);
    // Their starts, sorted, and then one text again.
    WfCorpusVec starts = { 0 };
    for (char* line = (char*)lines.text.data; line != NULL && *line != '\0'; line += strlen(line) + 1u)
    {
        const char** const start = (const char**)wf_corpus_vec_add(&starts, 1u, sizeof(*start));
        if (start != NULL)
        {
            *start = line;
        }
        *strchr(line, '\n') = '\0';
    }
    if (starts.count != 0u)
    {
        qsort(starts.data, starts.count, sizeof(const char*), wf_obj_by_line);
    }
    o->data_text_at = o->text.count;
    for (uint32_t i = 0u; i < starts.count; i += 1u)
    {
        wf_obj_print(o, "%s\n", ((const char* const*)starts.data)[i]);
    }
    (void)wf_corpus_vec_add(&o->text, 1u, 1u);
    if (lines.error[0] != '\0' || lines.text.failed || starts.failed)
    {
        wf_obj_fail(o, "out of memory, or a name is too long");
    }
    free(lines.text.data);
    free(starts.data);
}

// Free with wf_obj_free, also after a failure, which O->error says.
static bool wf_obj_load(WfObj* o, const char* path, const char* objdump, const char* readobj)
{
    memset(o, 0, sizeof(*o));
    o->file = wf_corpus_read_file(path, &o->file_bytes);
    uint8_t* const image = o->file != NULL ? (uint8_t*)malloc(o->file_bytes + 1u) : NULL;
    if (image == NULL)
    {
        wf_obj_fail(o, "cannot read it");
    }
    else
    {
        memcpy(image, o->file, o->file_bytes);
        wf_obj_read_elf(o);
        // A table's bytes also throw off the decoding of what follows them, another table among it.
        bool again = true;
        while (again && o->error[0] == '\0')
        {
            wf_obj_disassemble(o, objdump, image);
            again = o->error[0] == '\0' && wf_obj_find_tables(o, image) != 0u;
        }
        if (o->error[0] == '\0')
        {
            wf_obj_read_relocs(o, readobj, path);
        }
        if (o->error[0] == '\0')
        {
            wf_obj_number(o);
        }
        WfObjFunc* const funcs = (WfObjFunc*)o->funcs.data;
        for (uint32_t i = 0u; i < o->funcs.count && o->error[0] == '\0'; i += 1u)
        {
            wf_obj_print_func(o, &funcs[i]);
        }
        if (o->error[0] == '\0')
        {
            wf_obj_print_data(o);
            qsort(funcs, o->funcs.count, sizeof(*funcs), wf_obj_by_name);
        }
        if (o->text.failed || o->tables.failed || o->rels.failed || o->funcs.failed)
        {
            wf_obj_fail(o, "out of memory");
        }
    }
    free(image);
    return o->error[0] == '\0';
}

static void wf_obj_free(WfObj* o)
{
    free(o->file);
    free(o->decoded);
    free(o->relocs);
    free(o->insns.data);
    free(o->funcs.data);
    free(o->rels.data);
    free(o->tables.data);
    free(o->text.data);
    memset(o, 0, sizeof(*o));
}

// Whether the texts are the same; else WHY says what differs first.
static bool wf_obj_same_text(const char* name, const char* a, const char* b, char* why, size_t cap)
{
    uint32_t line = 0u;
    const char* la = a;
    const char* lb = b;
    size_t i = 0u;
    for (; a[i] == b[i] && a[i] != '\0'; i += 1u)
    {
        if (a[i] == '\n')
        {
            line += 1u;
            la = a + i + 1u;
            lb = b + i + 1u;
        }
    }
    const bool same = a[i] == b[i];
    if (!same)
    {
        snprintf(why, cap, "%s, line %u: '%.*s' and '%.*s'", name, line, (int)strcspn(la, "\n"), la, (int)strcspn(lb, "\n"), lb);
    }
    return same;
}

// Whether A and B hold the same functions, each the same code, and the same data and visible symbols.
static bool wf_obj_same(const WfObj* a, const WfObj* b, char* why, size_t cap)
{
    const WfObjFunc* const fa = (const WfObjFunc*)a->funcs.data;
    const WfObjFunc* const fb = (const WfObjFunc*)b->funcs.data;
    bool same = true;
    for (uint32_t i = 0u; (i < a->funcs.count || i < b->funcs.count) && same; i += 1u)
    {
        const int order = i >= a->funcs.count ? 1 : i >= b->funcs.count ? -1 : strcmp(fa[i].name, fb[i].name);
        if (order != 0)
        {
            snprintf(why, cap, "only the %s object has the function '%s'", order < 0 ? "first" : "second", order < 0 ? fa[i].name : fb[i].name);
            same = false;
        }
        else
        {
            same = wf_obj_same_text(fa[i].name, (const char*)a->text.data + fa[i].text_at, (const char*)b->text.data + fb[i].text_at, why, cap);
        }
    }
    return same && wf_obj_same_text("data and symbols", (const char*)a->text.data + a->data_text_at,
                                    (const char*)b->text.data + b->data_text_at, why, cap);
}
