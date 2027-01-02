// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C's types and constant expressions, form by form and place by place (#4961). One rule has several copies in the engine: a
// reader of declarators or specifiers for each place, an evaluator for each kind of constant. A test for one form in one
// place misses the others, so this crosses forms with places (tests/compiler/sema_cells.c) and judges each cell, a unit
// of its own.
//
//   wf_sema --check DRIVER EXPECTED PICKS KNOWN CLANG [--jobs N] [-- DRIVER_ARGUMENT...]   judges a driver
//   wf_sema --list DRIVER EXPECTED PICKS KNOWN|- CLANG [--jobs N] [-- DRIVER_ARGUMENT...]  the lines that KNOWN lacks
//   wf_sema --refresh CLANG GCC EXPECTED PICKS [--jobs N]                                  writes EXPECTED
//   wf_sema --unit MATRIX ROW PLACE [OTHER_ROW]                                            prints a cell's unit
//   wf_sema --unit abi-v1 NUMBER                                                           one shared conversion
//   wf_sema --unit scope-v1 NUMBER                                                         one shared binding trace
//   wf_sema --unit pp-v1 NUMBER                                                            one shared preprocessing trace
//   wf_sema --unit batch-v1 NUMBER                                                         one shared batch isolation unit
//   wf_sema --unit num-v1 NUMBER                                                           one shared numeric boundary unit
//   wf_sema --unit limit-v1 NUMBER                                                         one shared registered-limit unit
//   wf_sema --batch DRIVER CLANG A..B [--jobs N] [-- DRIVER_ARGUMENT...]                   checks batch-vs-alone object invariance
//   wf_sema --limits DRIVER CLANG A..B [--jobs N] [-- DRIVER_ARGUMENT...]                  checks registered compiler limits
//   wf_sema --self-test CLANG                                                              planted faults must be found
//
// A cell's answer is a text: `refused` (exit 1, a message, no object), the value of the unit's `s` (a number, bytes, or an
// address as a name and an offset), what the program printed in a matrix that runs, or `broken: ...`. CLANG links those.
// A matrix's programs can have a common rest, a file beside EXPECTED that CLANG compiles, whatever the driver.
// `5` is a number of four bytes, `5 (8 bytes)` one of eight. Every program runs twice: it can have crashed (`ends: ...`), or
// not have answered the same (`unsteady`).
// Where the right answer is a refusal, a driver that accepts the unit answers `accepted`: its value would mean nothing.
//
// EXPECTED holds both compilers' answers for every cell, `CLANG || GCC` where they differ. PICKS, kept by hand, says for
// each difference whose answer is right and why; --refresh only reads it, and a difference without a pick fails. KNOWN,
// kept by hand, holds the cells that the driver is known to get wrong, by issue and by the slice of the plan that owns
// them, with its exact wrong answer. A wrong cell that KNOWN doesn't list fails, and so does a listed one that has become
// right or is wrong in another way. A broken cell always fails. KNOWN can be two files, `known.tsv,known-opt.tsv`: the
// second holds only the cells in which another driver differs from the first, `right` for one that it gets right.
//
// The files' lines are fields between tabs: MATRIX ROW ANSWER PLACE..., or MATRIX ROW PLACE ANSWER OTHER_ROW... in a matrix
// that crosses its rows with themselves, where EXPECTED has `*` for every other row that no line names. KNOWN's start with
// ISSUE SLICE, and there `*`, for the answer `accepted`, is every other row that has to be refused and that no line names;
// each of those cells is judged like one that is named. PICKS' are clang|gcc MATRIX ROW PLACE OTHER_ROW REASON, with `*` for any and `-` for no other row; the first
// that fits decides.
//
// Layout: cells (SemaCell, sema_expand); text and files; one object (SemaObject, sema_find_s, sema_answer); one cell (sema_compile,
// sema_run_program, sema_run_once); all cells (sema_compile_rests, sema_run); the files (sema_load, sema_load_picks, sema_write_lines); the judge
// (sema_outcome); the modes; main.
#define _GNU_SOURCE
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "sema_cells.c"

#define BUSTER_SEMA_ANSWER_BYTES 768u
#define BUSTER_SEMA_UNIT_BYTES 16384u
#define BUSTER_SEMA_PATH_BYTES 4096u
#define BUSTER_SEMA_MAX_JOBS 64u
#define BUSTER_SEMA_MAX_ARGUMENTS 16u
#define BUSTER_SEMA_MAX_PICKS 1024u
#define BUSTER_SEMA_MAX_FIELDS 256u
#define BUSTER_SEMA_MAX_SLICES 32u
#define BUSTER_SEMA_MAX_STARS 1024u
#define BUSTER_SEMA_TIMEOUT_SECONDS 20u
#define BUSTER_SEMA_RUN_TIMEOUT_SECONDS 10u
#define BUSTER_SEMA_MAX_VALUE_BYTES 48u
#define BUSTER_SEMA_MAX_REPORTS 30u
#define BUSTER_SEMA_OR " || "
#define BUSTER_SEMA_MATRICES BUSTER_SEMA_COUNT(sema_matrices)

typedef struct SemaText SemaText;
struct SemaText
{
    char bytes[BUSTER_SEMA_ANSWER_BYTES];
};

typedef struct SemaCell SemaCell;
struct SemaCell
{
    uint32_t matrix;
    uint32_t row;
    uint32_t place;
    uint32_t other; // the second row of a crossed matrix, else 0
};

// ---------------------------------------------------------------------------------------------------------------
// Cells. A matrix's cells stand together, in the order of its rows, then places, then other rows.

static const char* sema_row_name(const SemaRow* row)
{
    return row->name != NULL ? row->name : row->text;
}

static uint32_t sema_other_count(const SemaMatrix* m)
{
    return m->crossed ? m->row_count : 1u;
}

static uint32_t sema_matrix_cells(const SemaMatrix* m)
{
    return m->row_count * m->place_count * sema_other_count(m);
}

static uint32_t sema_matrix_base(uint32_t matrix)
{
    uint32_t result = 0u;
    for (uint32_t i = 0u; i < matrix; i += 1u)
    {
        result += sema_matrix_cells(&sema_matrices[i]);
    }
    return result;
}

static uint32_t sema_cell_index(SemaCell cell)
{
    const SemaMatrix* const m = &sema_matrices[cell.matrix];
    return sema_matrix_base(cell.matrix) + (cell.row * m->place_count + cell.place) * sema_other_count(m) + cell.other;
}

static SemaCell sema_cell_at(uint32_t index)
{
    SemaCell cell = { 0 };
    uint32_t left = index;
    while (left >= sema_matrix_cells(&sema_matrices[cell.matrix]))
    {
        left -= sema_matrix_cells(&sema_matrices[cell.matrix]);
        cell.matrix += 1u;
    }
    const SemaMatrix* const m = &sema_matrices[cell.matrix];
    cell.other = left % sema_other_count(m);
    left /= sema_other_count(m);
    cell.place = left % m->place_count;
    cell.row = left / m->place_count;
    return cell;
}

typedef struct SemaBuffer SemaBuffer;
struct SemaBuffer
{
    char* bytes;
    uint32_t cap;
    uint32_t used; // more than cap - 1 once something didn't fit
};

static void sema_put(SemaBuffer* out, const char* bytes, size_t n)
{
    if (out->used + n < out->cap)
    {
        memcpy(out->bytes + out->used, bytes, n);
        out->bytes[out->used + n] = '\0';
    }
    out->used += (uint32_t)n;
}

// The row's text from its `skip`th byte on, with the n bytes of name for its `@`.
static void sema_put_row(SemaBuffer* out, const SemaRow* row, size_t skip, const char* name, size_t n)
{
    const char* const text = row->text + skip;
    const char* const at = strchr(text, '@');
    if (at == NULL)
    {
        sema_put(out, text, strlen(text));
    }
    else
    {
        sema_put(out, text, (size_t)(at - text));
        sema_put(out, name, n);
        sema_put(out, at + 1, strlen(at + 1));
    }
}

// Writes text with the row's parts for its `%`s (tests/compiler/sema_cells.c).
static void sema_expand(SemaBuffer* out, const char* text, const SemaRow* row, const SemaRow* other)
{
    const char* p = text;
    while (*p != '\0')
    {
        const char* const percent = strchr(p, '%');
        const size_t plain = percent != NULL ? (size_t)(percent - p) : strlen(p);
        sema_put(out, p, plain);
        p += plain;
        if (percent != NULL)
        {
            const char kind = p[1];
            const char* const name = p + 3;
            const char* const close = kind == 'R' || kind == 'D' || kind == 'V' ? strchr(name, '}') : NULL;
            const size_t n = close != NULL ? (size_t)(close - name) : 0u;
            if (kind == 'R')
            {
                sema_put_row(out, row, 0u, name, n);
            }
            else if (kind == 'D')
            {
                sema_put_row(out, row, strlen(row->spec) + 1u, name, n);
            }
            else if (kind == 'V')
            {
                sema_put_row(out, other, 0u, name, n);
            }
            else
            {
                const char* const part = kind == '1' ? row->more : (kind == '2' ? row->spec : "%");
                sema_put(out, part != NULL ? part : "", part != NULL ? strlen(part) : 0u);
            }
            p = close != NULL ? close + 1 : p + 2;
        }
    }
}

// The cell's unit, in dst. False if it doesn't fit.
static bool sema_unit(SemaCell cell, char* dst, uint32_t cap)
{
    const SemaMatrix* const m = &sema_matrices[cell.matrix];
    SemaBuffer out = {
        .bytes = dst,
        .cap = cap,
        .used = 0u,
    };
    dst[0] = '\0';
    sema_expand(&out, m->head, &m->rows[cell.row], &m->rows[cell.other]);
    sema_expand(&out, m->places[cell.place].text, &m->rows[cell.row], &m->rows[cell.other]);
    return out.used < out.cap;
}

static uint64_t sema_digest_text(uint64_t digest, const char* text)
{
    uint64_t result = digest;
    for (const char* p = text != NULL ? text : ""; *p != '\0'; p += 1)
    {
        result = (result ^ (uint8_t)*p) * UINT64_C(0x100000001b3);
    }
    return (result ^ 0xffu) * UINT64_C(0x100000001b3);
}

// FNV-1a over every text of the tables, so that EXPECTED's `*` can't answer for a cell added since it was written.
static uint64_t sema_digest(void)
{
    uint64_t result = UINT64_C(0xcbf29ce484222325);
    for (uint32_t i = 0u; i < BUSTER_SEMA_MATRICES; i += 1u)
    {
        const SemaMatrix* const m = &sema_matrices[i];
        result = sema_digest_text(sema_digest_text(result, m->name), m->head);
        for (uint32_t r = 0u; r < m->row_count; r += 1u)
        {
            result = sema_digest_text(sema_digest_text(result, m->rows[r].text), m->rows[r].more);
            result = sema_digest_text(sema_digest_text(result, m->rows[r].spec), m->rows[r].name);
        }
        for (uint32_t p = 0u; p < m->place_count; p += 1u)
        {
            result = sema_digest_text(sema_digest_text(result, m->places[p].name), m->places[p].text);
        }
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------
// Text and files.

// The file's bytes, zero-terminated, in memory the caller frees; NULL if it can't be read.
static uint8_t* sema_read(const char* path, size_t* out_size)
{
    uint8_t* result = NULL;
    size_t size = 0u;
    FILE* const file = fopen(path, "rb");
    struct stat st;
    if (file != NULL && fstat(fileno(file), &st) == 0)
    {
        size = (size_t)st.st_size;
        result = calloc(size + 1u, 1u);
        if (result != NULL && fread(result, 1u, size, file) != size)
        {
            free(result);
            result = NULL;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    *out_size = result != NULL ? size : 0u;
    return result;
}

static bool sema_starts_with(const char* text, const char* prefix)
{
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

// ---------------------------------------------------------------------------------------------------------------
// One object.

typedef struct SemaObject SemaObject;
struct SemaObject
{
    const uint8_t* bytes;
    size_t size;
    Elf64_Ehdr header;
    uint32_t sections;
    Elf64_Shdr symtab;
    uint32_t symbols;
};

// n bytes at offset, or zeros where the object is too short.
static void sema_take(const SemaObject* o, uint64_t offset, void* dst, size_t n)
{
    memset(dst, 0, n);
    if (offset <= o->size && n <= o->size - offset)
    {
        memcpy(dst, o->bytes + offset, n);
    }
}

static Elf64_Shdr sema_section(const SemaObject* o, uint32_t index)
{
    Elf64_Shdr section = { 0 };
    if (index < o->sections)
    {
        sema_take(o, o->header.e_shoff + (uint64_t)index * sizeof(section), &section, sizeof(section));
    }
    return section;
}

static SemaObject sema_object(const uint8_t* bytes, size_t size)
{
    SemaObject o = {
        .bytes = bytes,
        .size = size,
    };
    sema_take(&o, 0u, &o.header, sizeof(o.header));
    o.sections = memcmp(o.header.e_ident, ELFMAG, SELFMAG) == 0 ? o.header.e_shnum : 0u;
    for (uint32_t i = 0u; i < o.sections; i += 1u)
    {
        const Elf64_Shdr section = sema_section(&o, i);
        if (section.sh_type == SHT_SYMTAB)
        {
            o.symtab = section;
            o.symbols = (uint32_t)(section.sh_size / sizeof(Elf64_Sym));
        }
    }
    return o;
}

static Elf64_Sym sema_symbol(const SemaObject* o, uint32_t index)
{
    Elf64_Sym symbol = { 0 };
    if (index < o->symbols)
    {
        sema_take(o, o->symtab.sh_offset + (uint64_t)index * sizeof(symbol), &symbol, sizeof(symbol));
    }
    return symbol;
}

// The symbol's name, or "" for none or one that the string table cuts short.
static const char* sema_symbol_name(const SemaObject* o, const Elf64_Sym* symbol)
{
    const Elf64_Shdr strings = sema_section(o, o->symtab.sh_link);
    const uint64_t at = strings.sh_offset + symbol->st_name;
    const bool whole = at < o->size && memchr(o->bytes + at, 0, o->size - at) != NULL;
    return whole ? (const char*)(o->bytes + at) : "";
}

// Whether the unit gave the symbol its name. Compilers name strings and compound literals themselves.
static bool sema_is_user_name(const char* name)
{
    return name[0] != '\0' && strchr(name, '.') == NULL && !sema_starts_with(name, "__compound_literal");
}

// `s`, or a static local of that name: `f.s` (clang), `s.0` (gcc), `s` (buster).
static bool sema_is_s(const char* name)
{
    const size_t n = strlen(name);
    return strcmp(name, "s") == 0 || (n > 2u && strcmp(name + n - 2u, ".s") == 0) || (n > 2u && sema_starts_with(name, "s.") && strspn(name + 2, "0123456789") == n - 2u);
}

// The relocation at offset of a section.
static bool sema_relocation(const SemaObject* o, uint32_t section_index, uint64_t offset, Elf64_Rela* out)
{
    bool found = false;
    for (uint32_t i = 0u; i < o->sections && !found; i += 1u)
    {
        const Elf64_Shdr section = sema_section(o, i);
        const uint64_t count = section.sh_type == SHT_RELA && section.sh_info == section_index ? section.sh_size / sizeof(*out) : 0u;
        for (uint64_t k = 0u; k < count && !found; k += 1u)
        {
            sema_take(o, section.sh_offset + k * sizeof(*out), out, sizeof(*out));
            found = out->r_offset == offset;
        }
    }
    return found;
}

// Where a relocation points: a name of the unit and an offset, or, for a string or a compound literal, what is there.
static void sema_put_address(const SemaObject* o, const Elf64_Rela* rela, SemaBuffer* out)
{
    char text[96];
    const Elf64_Sym symbol = sema_symbol(o, (uint32_t)ELF64_R_SYM(rela->r_info));
    const char* name = sema_symbol_name(o, &symbol);
    int64_t offset = rela->r_addend;
    const uint64_t target = symbol.st_value + (uint64_t)rela->r_addend;
    if (ELF64_ST_TYPE(symbol.st_info) == STT_SECTION || !sema_is_user_name(name))
    {
        name = "";
        for (uint32_t i = 0u; i < o->symbols && name[0] == '\0'; i += 1u)
        {
            const Elf64_Sym home = sema_symbol(o, i);
            const uint32_t type = ELF64_ST_TYPE(home.st_info);
            const bool covers = home.st_shndx == symbol.st_shndx && target >= home.st_value && target - home.st_value < home.st_size;
            if (covers && (type == STT_OBJECT || type == STT_FUNC) && sema_is_user_name(sema_symbol_name(o, &home)))
            {
                name = sema_symbol_name(o, &home);
                offset = (int64_t)(target - home.st_value);
            }
        }
    }
    if (ELF64_R_TYPE(rela->r_info) != R_X86_64_64)
    {
        snprintf(text, sizeof(text), "relocation type %u", (unsigned)ELF64_R_TYPE(rela->r_info));
    }
    else if (name[0] != '\0')
    {
        snprintf(text, sizeof(text), offset != 0 ? "&%.60s%+lld" : "&%.60s", name, (long long)offset);
    }
    else
    {
        const Elf64_Shdr section = sema_section(o, symbol.st_shndx);
        uint8_t there[8];
        sema_take(o, section.sh_offset + target, there, sizeof(there));
        const uint32_t length = (uint32_t)strnlen((const char*)there, sizeof(there));
        bool string = length != 0u && length < sizeof(there);
        for (uint32_t i = 0u; i < length; i += 1u)
        {
            string = string && there[i] >= 0x20u && there[i] < 0x7fu;
        }
        if (string)
        {
            snprintf(text, sizeof(text), "&\"%.8s\"", (const char*)there);
        }
        else
        {
            snprintf(text, sizeof(text), "&<%02x%02x%02x%02x>", there[0], there[1], there[2], there[3]);
        }
    }
    sema_put(out, text, strlen(text));
}

// Where the object keeps `s`; st_shndx is SHN_UNDEF if it has none. buster-opt gives a static local no symbol. Its
// function returns the address and is the unit's last item, so the object is what that address names, up to the end of its
// section.
static Elf64_Sym sema_find_s(const SemaObject* o)
{
    Elf64_Sym s = { 0 };
    for (uint32_t i = 0u; i < o->symbols && s.st_shndx == SHN_UNDEF; i += 1u)
    {
        const Elf64_Sym symbol = sema_symbol(o, i);
        const uint32_t type = ELF64_ST_TYPE(symbol.st_info);
        s = (type == STT_OBJECT || type == STT_TLS) && symbol.st_shndx != SHN_UNDEF && sema_is_s(sema_symbol_name(o, &symbol)) ? symbol : s;
    }
    const bool named = s.st_shndx != SHN_UNDEF;
    for (uint32_t i = 0u; i < o->sections && !named; i += 1u)
    {
        const Elf64_Shdr relocations = sema_section(o, i);
        const bool code = relocations.sh_type == SHT_RELA && (sema_section(o, relocations.sh_info).sh_flags & SHF_EXECINSTR) != 0u;
        const uint64_t count = code ? relocations.sh_size / sizeof(Elf64_Rela) : 0u;
        for (uint64_t k = 0u; k < count; k += 1u)
        {
            Elf64_Rela rela;
            sema_take(o, relocations.sh_offset + k * sizeof(rela), &rela, sizeof(rela));
            const Elf64_Sym symbol = sema_symbol(o, (uint32_t)ELF64_R_SYM(rela.r_info));
            const Elf64_Shdr home = sema_section(o, symbol.st_shndx);
            // The address counts from the end of the four bytes that hold it.
            const uint64_t at = (uint64_t)rela.r_addend + 4u;
            if (ELF64_R_TYPE(rela.r_info) == R_X86_64_PC32 && ELF64_ST_TYPE(symbol.st_info) == STT_SECTION && (home.sh_flags & SHF_WRITE) != 0u && at < home.sh_size)
            {
                s.st_shndx = symbol.st_shndx;
                s.st_value = at;
                s.st_size = home.sh_size - at;
            }
        }
    }
    return s;
}

// The value of the object's `s`: a number of 1, 2, 4 or 8 bytes, or its bytes, with an address where one is relocated. A
// number says its size unless it has an int's, so that equal values in objects of other sizes are other answers.
static void sema_answer(const uint8_t* bytes, size_t size, SemaText* text)
{
    const SemaObject o = sema_object(bytes, size);
    const Elf64_Sym s = sema_find_s(&o);
    const Elf64_Shdr home = sema_section(&o, s.st_shndx);
    if (s.st_shndx == SHN_UNDEF)
    {
        snprintf(text->bytes, sizeof(text->bytes), "broken: no symbol s");
    }
    else if (s.st_size > BUSTER_SEMA_MAX_VALUE_BYTES || (home.sh_type != SHT_NOBITS && (s.st_value > home.sh_size || s.st_size > home.sh_size - s.st_value)))
    {
        snprintf(text->bytes, sizeof(text->bytes), "broken: s has %llu bytes", (unsigned long long)s.st_size);
    }
    else
    {
        uint8_t value[BUSTER_SEMA_MAX_VALUE_BYTES] = { 0 };
        if (home.sh_type != SHT_NOBITS)
        {
            sema_take(&o, home.sh_offset + s.st_value, value, (size_t)s.st_size);
        }
        Elf64_Rela rela;
        bool relocated = false;
        for (uint64_t at = 0u; at < s.st_size && !relocated; at += 1u)
        {
            relocated = sema_relocation(&o, s.st_shndx, s.st_value + at, &rela);
        }
        SemaBuffer out = {
            .bytes = text->bytes,
            .cap = sizeof(text->bytes),
        };
        const bool number = !relocated && (s.st_size == 1u || s.st_size == 2u || s.st_size == 4u || s.st_size == 8u);
        if (number)
        {
            int64_t wide = 0;
            memcpy(&wide, value, (size_t)s.st_size);
            const uint32_t shift = 64u - 8u * (uint32_t)s.st_size;
            char number_text[48];
            snprintf(number_text, sizeof(number_text), "%lld", (long long)((int64_t)((uint64_t)wide << shift) >> shift));
            sema_put(&out, number_text, strlen(number_text));
            if (s.st_size != 4u)
            {
                snprintf(number_text, sizeof(number_text), " (%u byte%s)", (unsigned)s.st_size, s.st_size == 1u ? "" : "s");
                sema_put(&out, number_text, strlen(number_text));
            }
        }
        else
        {
            text->bytes[0] = '\0';
            sema_put(&out, "{", 1u);
            uint64_t at = 0u;
            bool behind_address = false;
            while (at < s.st_size)
            {
                if (sema_relocation(&o, s.st_shndx, s.st_value + at, &rela))
                {
                    // An address fills eight bytes, and the object can be too short for it.
                    const bool fits = s.st_size - at >= 8u;
                    sema_put(&out, " ", 1u);
                    sema_put_address(&o, &rela, &out);
                    sema_put(&out, " past the end", fits ? 0u : 13u);
                    behind_address = true;
                    at += 8u;
                }
                else
                {
                    char hex[4];
                    snprintf(hex, sizeof(hex), "%s%02x", (at & 7u) == 0u || behind_address ? " " : "", value[at]);
                    sema_put(&out, hex, strlen(hex));
                    behind_address = false;
                    at += 1u;
                }
            }
            sema_put(&out, " }", 2u);
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// One cell.

typedef struct SemaDriver SemaDriver;
struct SemaDriver
{
    const char* path;
    const char* arguments[BUSTER_SEMA_MAX_ARGUMENTS];
    uint32_t argument_count;
    const char* linker;        // clang, which links the cells that run
    const char* link_argument; // the sanitizer that their link needs, or NULL
    const char* expected;      // EXPECTED's path, or NULL: the files with the rest of a matrix's programs stand beside it
};

// The directory that holds a driver's EXPECTED.
static void sema_directory(const SemaDriver* driver, char dst[static BUSTER_SEMA_PATH_BYTES])
{
    const char* const path = driver->expected != NULL ? driver->expected : "";
    const char* const slash = strrchr(path, '/');
    snprintf(dst, BUSTER_SEMA_PATH_BYTES, "%.*s", slash != NULL ? (int)(slash - path) : 1, slash != NULL ? path : ".");
}

static int64_t sema_milliseconds(void)
{
    struct timespec now = { 0 };
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

// Waits for the process for at most LIMIT milliseconds, then ends it with SIGALRM, and after as long again with SIGKILL. PIDFD is
// readable once the process has ended; without one (-1) this looks every millisecond. A signal only makes it look again: the
// deadline stays. The wait status, or -1.
static int sema_wait(pid_t pid, int pidfd, uint32_t limit)
{
    static const int endings[] = {
        SIGALRM,
        SIGKILL,
    };
    int status = -1;
    int64_t deadline = sema_milliseconds() + limit;
    uint32_t sent = 0u;
    pid_t got = waitpid(pid, &status, WNOHANG);
    while (got == 0 || (got < 0 && errno == EINTR))
    {
        const int64_t left = deadline - sema_milliseconds();
        if (left <= 0 && sent < BUSTER_SEMA_COUNT(endings))
        {
            (void)kill(pid, endings[sent]);
            sent += 1u;
            deadline += limit;
        }
        else
        {
            struct pollfd ended = {
                .fd = pidfd,
                .events = POLLIN,
            };
            (void)poll(&ended, pidfd >= 0 ? 1u : 0u, pidfd >= 0 && left > 0 ? (int)left : 1);
        }
        got = waitpid(pid, &status, WNOHANG);
    }
    return got == pid ? status : -1;
}

// Runs argv with its output in log, for at most LIMIT milliseconds. Its wait status, or -1. A fork would copy the page tables of
// all the lists for each of these 50,000 processes; posix_spawn doesn't.
static int sema_spawn_by(const char* const* argv, const char* log, uint32_t limit, bool with_pidfd)
{
    int status = -1;
    pid_t pid = -1;
    posix_spawn_file_actions_t files;
    if (posix_spawn_file_actions_init(&files) == 0)
    {
        const bool ready = posix_spawn_file_actions_addopen(&files, 1, log, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 && posix_spawn_file_actions_adddup2(&files, 1, 2) == 0;
        if (ready && posix_spawnp(&pid, argv[0], &files, NULL, (char* const*)argv, environ) == 0)
        {
            const int pidfd = with_pidfd ? (int)syscall(SYS_pidfd_open, pid, 0u) : -1;
            status = sema_wait(pid, pidfd, limit);
            if (pidfd >= 0)
            {
                (void)close(pidfd);
            }
        }
        (void)posix_spawn_file_actions_destroy(&files);
    }
    return status;
}

static int sema_spawn(const char* const* argv, const char* log, uint32_t seconds)
{
    return sema_spawn_by(argv, log, seconds * 1000u, true);
}

static int sema_spawn_in(const char* work_dir, const char* const* argv, const char* log, uint32_t seconds)
{
    int status = -1;
    char cwd[BUSTER_SEMA_PATH_BYTES];
    char resolved[2 * BUSTER_SEMA_PATH_BYTES];
    const char* args[BUSTER_SEMA_MAX_ARGUMENTS + 384];
    uint32_t count = 0;
    bool ok = argv[0] != NULL;
    const bool relative = ok && argv[0][0] != '/' && strchr(argv[0], '/') != NULL;
    if (relative)
    {
        ok = getcwd(cwd, sizeof(cwd)) != NULL;
        if (ok)
        {
            const int n = snprintf(resolved, sizeof(resolved), "%s/%s", cwd, argv[0]);
            ok = n > 0 && (size_t)n < sizeof(resolved);
        }
    }
    for (uint32_t i = 0; ok && argv[i] != NULL; i += 1)
    {
        ok = count + 1 < BUSTER_SEMA_COUNT(args);
        if (ok)
        {
            args[count++] = i == 0 && relative ? resolved : argv[i];
        }
    }
    args[count] = NULL;
    pid_t pid = -1;
    posix_spawn_file_actions_t files;
    if (ok && posix_spawn_file_actions_init(&files) == 0)
    {
        const bool ready = posix_spawn_file_actions_addopen(&files, 1, log, O_WRONLY | O_CREAT | O_TRUNC, 0644) == 0 &&
                           posix_spawn_file_actions_adddup2(&files, 1, 2) == 0 &&
                           (work_dir == NULL || posix_spawn_file_actions_addchdir_np(&files, work_dir) == 0);
        if (ready && posix_spawnp(&pid, args[0], &files, NULL, (char* const*)args, environ) == 0)
        {
            const int pidfd = (int)syscall(SYS_pidfd_open, pid, 0);
            status = sema_wait(pid, pidfd, seconds * 1000);
            if (pidfd >= 0)
            {
                (void)close(pidfd);
            }
        }
        (void)posix_spawn_file_actions_destroy(&files);
    }
    return status;
}

// Runs a program: the line it prints, or how it ended.
static void sema_run_once(const char* const* run, const char* log, SemaText* out)
{
    const int status = sema_spawn(run, log, BUSTER_SEMA_RUN_TIMEOUT_SECONDS);
    size_t size = 0u;
    char* const text = (char*)sema_read(log, &size);
    const bool line = text != NULL && size >= 2u && size < sizeof(out->bytes) && strchr(text, '\n') == text + size - 1u && strlen(text) == size;
    if (status >= 0 && WIFSIGNALED(status))
    {
        snprintf(out->bytes, sizeof(out->bytes), "ends: signal %d", WTERMSIG(status));
    }
    else if (status != 0)
    {
        snprintf(out->bytes, sizeof(out->bytes), "ends: exit %d", status > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    }
    else if (!line)
    {
        snprintf(out->bytes, sizeof(out->bytes), "ends: incomplete output");
    }
    else
    {
        text[size - 1u] = '\0';
        snprintf(out->bytes, sizeof(out->bytes), "%s", text);
    }
    free(text);
}

// Links the object, with the matrix's rest if it has one, and runs it twice, the second time with a larger environment and so
// with its stack in another place. A program that doesn't answer the same prints an address or what was left in memory, and is
// right by luck at best: the answer is `unsteady`. That holds for a driver's programs and for the reference compilers'.
static void sema_run_program(const SemaDriver* driver, const char* object, const char* rest, const char* program, const char* log, SemaText* out)
{
    const char* link[10] = {
        driver->linker,
        "-w",
        "-no-pie",
        object,
        "-o",
        program,
    };
    uint32_t links = 6u;
    if (rest != NULL)
    {
        link[links++] = rest;
        link[links++] = "-latomic";
    }
    link[links] = driver->link_argument;
    const char* const run[] = {
        "env",
        "-u",
        "WF_SEMA",
        program,
        NULL,
    };
    const char* const again[] = {
        "env",
        "WF_SEMA=moves the stack by more than the sixteen bytes that its alignment could hide, whatever the kernel does",
        program,
        NULL,
    };
    (void)unlink(program);
    if (sema_spawn(link, log, BUSTER_SEMA_TIMEOUT_SECONDS) != 0)
    {
        snprintf(out->bytes, sizeof(out->bytes), "broken: does not link");
    }
    else
    {
        SemaText second = { { 0 } };
        sema_run_once(run, log, out);
        sema_run_once(again, log, &second);
        if (strcmp(second.bytes, out->bytes) != 0)
        {
            snprintf(out->bytes, sizeof(out->bytes), "unsteady");
        }
    }
}

// The object of a matrix's rest in dir.
static void sema_rest_object(const char* dir, const char* rest, char dst[static BUSTER_SEMA_PATH_BYTES])
{
    snprintf(dst, BUSTER_SEMA_PATH_BYTES, "%s/%s.o", dir, rest);
}

// Compiles text with the driver in dir, whose files are named after job, and stores its answer. `right` is the right one,
// or NULL while it isn't known. REST is the matrix's.
static void sema_compile(const SemaDriver* driver, const char* dir, uint32_t job, const char* text, bool runs, const char* rest, const char* right, SemaText* out)
{
    char directory[BUSTER_SEMA_PATH_BYTES];
    char include[BUSTER_SEMA_PATH_BYTES + 2u];
    char rest_object[BUSTER_SEMA_PATH_BYTES];
    char unit[BUSTER_SEMA_PATH_BYTES];
    char object[BUSTER_SEMA_PATH_BYTES];
    char log[BUSTER_SEMA_PATH_BYTES];
    char program[BUSTER_SEMA_PATH_BYTES];
    snprintf(unit, sizeof(unit), "%s/%u.c", dir, job);
    snprintf(object, sizeof(object), "%s/%u.o", dir, job);
    snprintf(log, sizeof(log), "%s/%u.txt", dir, job);
    snprintf(program, sizeof(program), "%s/%u.x", dir, job);
    (void)unlink(object);
    FILE* const file = fopen(unit, "wb");
    const size_t n = strlen(text);
    const bool written = file != NULL && fwrite(text, 1u, n, file) == n;
    const bool closed = file != NULL && fclose(file) == 0;
    const char* argv[BUSTER_SEMA_MAX_ARGUMENTS + 9u] = { driver->path };
    uint32_t argc = 1u;
    for (uint32_t i = 0u; i < driver->argument_count; i += 1u)
    {
        argv[argc++] = driver->arguments[i];
    }
    argv[argc++] = "-w";
    argv[argc++] = "-std=gnu17";
    argv[argc++] = "-c";
    argv[argc++] = unit;
    argv[argc++] = "-o";
    argv[argc++] = object;
    if (rest != NULL)
    {
        sema_directory(driver, directory);
        snprintf(include, sizeof(include), "-I%s", directory);
        argv[argc++] = include;
        sema_rest_object(dir, rest, rest_object);
    }
    const int status = written && closed ? sema_spawn(argv, log, BUSTER_SEMA_TIMEOUT_SECONDS) : -1;
    struct stat st;
    const bool message = stat(log, &st) == 0 && st.st_size > 0;
    size_t size = 0u;
    uint8_t* const bytes = sema_read(object, &size);
    if (status == 0 && bytes != NULL && right != NULL && strcmp(right, "refused") == 0)
    {
        snprintf(out->bytes, sizeof(out->bytes), "accepted");
    }
    else if (status == 0 && bytes != NULL && runs)
    {
        sema_run_program(driver, object, rest != NULL ? rest_object : NULL, program, log, out);
    }
    else if (status == 0 && bytes != NULL)
    {
        sema_answer(bytes, size, out);
    }
    else if (status > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 1 && bytes == NULL && message)
    {
        snprintf(out->bytes, sizeof(out->bytes), "refused");
    }
    else
    {
        snprintf(out->bytes, sizeof(out->bytes), "broken: wait status 0x%x, %s object, %s message", (unsigned)status, bytes != NULL ? "an" : "no", message ? "a" : "no");
    }
    free(bytes);
}

// ---------------------------------------------------------------------------------------------------------------
// All cells.

static void sema_remove_files(const char* dir, uint32_t job)
{
    static const char* const suffixes[] = {
        "c",
        "o",
        "txt",
        "x",
    };
    for (uint32_t k = 0u; k < BUSTER_SEMA_COUNT(suffixes); k += 1u)
    {
        char path[BUSTER_SEMA_PATH_BYTES];
        snprintf(path, sizeof(path), "%s/%u.%s", dir, job, suffixes[k]);
        (void)unlink(path);
    }
}

static void sema_remove_dir(const char* path, uint32_t depth)
{
    DIR* const dir = opendir(path);
    if (dir != NULL)
    {
        struct dirent* entry = readdir(dir);
        while (entry != NULL)
        {
            if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
            {
                char child[BUSTER_SEMA_PATH_BYTES];
                const int n = snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
                if (n > 0 && (size_t)n < sizeof(child))
                {
                    struct stat st;
                    if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode) && depth > 0)
                    {
                        sema_remove_dir(child, depth - 1);
                    }
                    else
                    {
                        (void)unlink(child);
                    }
                }
            }
            entry = readdir(dir);
        }
        (void)closedir(dir);
    }
    (void)rmdir(path);
}

// Compiles in dir what the matrices' programs have in common, with the sanitizer that their link has.
static bool sema_compile_rests(const SemaDriver* driver, const char* dir)
{
    char directory[BUSTER_SEMA_PATH_BYTES];
    char log[BUSTER_SEMA_PATH_BYTES];
    bool ok = true;
    sema_directory(driver, directory);
    snprintf(log, sizeof(log), "%s/rest.txt", dir);
    for (uint32_t i = 0u; i < BUSTER_SEMA_MATRICES && ok; i += 1u)
    {
        const char* const rest = sema_matrices[i].rest;
        if (rest != NULL)
        {
            char source[2u * BUSTER_SEMA_PATH_BYTES];
            char object[BUSTER_SEMA_PATH_BYTES];
            snprintf(source, sizeof(source), "%s/%s", directory, rest);
            sema_rest_object(dir, rest, object);
            const char* const argv[] = {
                driver->linker,
                "-w",
                "-std=gnu17",
                "-O1",
                "-c",
                source,
                "-o",
                object,
                driver->link_argument,
                driver->link_argument != NULL ? "-fno-sanitize-recover=all" : NULL,
                NULL,
            };
            ok = access(object, F_OK) == 0 || sema_spawn(argv, log, BUSTER_SEMA_TIMEOUT_SECONDS) == 0;
            if (!ok)
            {
                size_t size = 0u;
                char* const text = (char*)sema_read(log, &size);
                fprintf(stderr, "sema: %s does not compile:\n%s\n", source, text != NULL ? text : "");
                free(text);
            }
        }
    }
    (void)unlink(log);
    return ok;
}

static void sema_remove_rests(const char* dir)
{
    for (uint32_t i = 0u; i < BUSTER_SEMA_MATRICES; i += 1u)
    {
        if (sema_matrices[i].rest != NULL)
        {
            char object[BUSTER_SEMA_PATH_BYTES];
            sema_rest_object(dir, sema_matrices[i].rest, object);
            (void)unlink(object);
        }
    }
}

// The cells' answers from the driver, computed by `jobs` processes in memory shared with them; NULL if that fails. `right`
// has the right ones, or is NULL. With runs_only, only those of the matrices that run.
static SemaText* sema_run(const SemaDriver* driver, uint32_t jobs, const SemaText* right, bool runs_only)
{
    const uint32_t total = sema_matrix_base(BUSTER_SEMA_MATRICES);
    char dir[] = "/tmp/wf_sema.XXXXXX";
    void* const map = mmap(NULL, (size_t)total * sizeof(SemaText), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    const bool made = mkdtemp(dir) != NULL;
    SemaText* result = map != MAP_FAILED && made && sema_compile_rests(driver, dir) ? map : NULL;
    pid_t pids[BUSTER_SEMA_MAX_JOBS];
    for (uint32_t j = 0u; result != NULL && j < jobs; j += 1u)
    {
        pids[j] = fork();
        if (pids[j] == 0)
        {
            static char unit[BUSTER_SEMA_UNIT_BYTES];
            for (uint32_t i = j; i < total; i += jobs)
            {
                const SemaCell cell = sema_cell_at(i);
                const SemaMatrix* const m = &sema_matrices[cell.matrix];
                if (!sema_unit(cell, unit, sizeof(unit)))
                {
                    snprintf(result[i].bytes, sizeof(result[i].bytes), "broken: the unit is too long");
                }
                else if (m->runs || !runs_only)
                {
                    sema_compile(driver, dir, j, unit, m->runs, m->rest, right != NULL ? right[i].bytes : NULL, &result[i]);
                }
            }
            _exit(0);
        }
    }
    bool ok = result != NULL;
    for (uint32_t j = 0u; result != NULL && j < jobs; j += 1u)
    {
        int status = -1;
        ok = pids[j] > 0 && waitpid(pids[j], &status, 0) == pids[j] && status == 0 && ok;
        sema_remove_files(dir, j);
    }
    if (made)
    {
        sema_remove_rests(dir);
        (void)rmdir(dir);
    }
    if (!ok)
    {
        fprintf(stderr, "sema: could not run every cell\n");
    }
    return ok ? result : NULL;
}

// ---------------------------------------------------------------------------------------------------------------
// The files.

typedef struct SemaList SemaList;
struct SemaList
{
    SemaText* answer; // one a cell; empty where the file has no line for it
    SemaText* issue;  // KNOWN's
    SemaText* slice;  // KNOWN's
};

typedef struct SemaPick SemaPick;
struct SemaPick
{
    const char* field[6]; // clang or gcc, matrix, row, place, other row, reason
    uint32_t line;
    uint32_t used; // the differences it decides
};

typedef struct SemaPicks SemaPicks;
struct SemaPicks
{
    char* text;
    uint32_t count;
    SemaPick pick[BUSTER_SEMA_MAX_PICKS];
};

static SemaList sema_list_new(void)
{
    const uint32_t total = sema_matrix_base(BUSTER_SEMA_MATRICES);
    const SemaList list = {
        .answer = calloc(total, sizeof(SemaText)),
        .issue = calloc(total, sizeof(SemaText)),
        .slice = calloc(total, sizeof(SemaText)),
    };
    return list;
}

static void sema_list_free(SemaList* list)
{
    free(list->answer);
    free(list->issue);
    free(list->slice);
}

static uint32_t sema_find_matrix(const char* name)
{
    uint32_t result = UINT32_MAX;
    for (uint32_t i = 0u; i < BUSTER_SEMA_MATRICES && result == UINT32_MAX; i += 1u)
    {
        result = strcmp(sema_matrices[i].name, name) == 0 ? i : result;
    }
    return result;
}

static uint32_t sema_find_row(const SemaMatrix* m, const char* name)
{
    uint32_t result = UINT32_MAX;
    for (uint32_t i = 0u; i < m->row_count && result == UINT32_MAX; i += 1u)
    {
        result = strcmp(sema_row_name(&m->rows[i]), name) == 0 ? i : result;
    }
    return result;
}

static uint32_t sema_find_place(const SemaMatrix* m, const char* name)
{
    uint32_t result = UINT32_MAX;
    for (uint32_t i = 0u; i < m->place_count && result == UINT32_MAX; i += 1u)
    {
        result = strcmp(m->places[i].name, name) == 0 ? i : result;
    }
    return result;
}

// Cuts the line at its tabs. The number of fields, or 0 for too many.
static uint32_t sema_split(char* line, char** field)
{
    uint32_t count = 1u;
    field[0] = line;
    for (char* tab = strchr(line, '\t'); tab != NULL && count <= BUSTER_SEMA_MAX_FIELDS; tab = strchr(tab, '\t'))
    {
        *tab = '\0';
        tab += 1;
        if (count < BUSTER_SEMA_MAX_FIELDS)
        {
            field[count] = tab;
        }
        count += 1u;
    }
    return count <= BUSTER_SEMA_MAX_FIELDS ? count : 0u;
}

// A line that ends in `*`: its answer is for the cells of first's row and place that no line names.
typedef struct SemaStar SemaStar;
struct SemaStar
{
    SemaCell first;
    const char* answer;
    const char* issue;
    const char* slice;
};

typedef struct SemaStars SemaStars;
struct SemaStars
{
    uint32_t count;
    SemaStar star[BUSTER_SEMA_MAX_STARS];
};

static void sema_store(SemaList* out, uint32_t index, const char* answer, const char* issue, const char* slice)
{
    snprintf(out->answer[index].bytes, BUSTER_SEMA_ANSWER_BYTES, "%s", answer);
    snprintf(out->issue[index].bytes, BUSTER_SEMA_ANSWER_BYTES, "%s", issue);
    snprintf(out->slice[index].bytes, BUSTER_SEMA_ANSWER_BYTES, "%s", slice);
}

// Stores a line's answer in each cell that it names. False, with a message, for a name of no table or a cell with two
// lines. A `*` is left to sema_load, in stars.
static bool sema_load_line(const char* name, uint32_t line, char* const* field, uint32_t fields, bool known, SemaList* out, SemaStars* stars)
{
    const uint32_t first = known ? 2u : 0u;
    const uint32_t matrix = fields >= first + 4u ? sema_find_matrix(field[first]) : UINT32_MAX;
    const SemaMatrix* const m = matrix != UINT32_MAX ? &sema_matrices[matrix] : NULL;
    const uint32_t need = m != NULL && m->crossed ? 5u : 4u;
    const uint32_t row = m != NULL && fields >= first + need ? sema_find_row(m, field[first + 1u]) : UINT32_MAX;
    const uint32_t place = row != UINT32_MAX && m->crossed ? sema_find_place(m, field[first + 2u]) : 0u;
    const char* const answer = row != UINT32_MAX ? field[first + need - 2u] : "";
    const bool labelled = !known || (field[0][0] == '#' && strspn(field[0] + 1, "0123456789") == strlen(field[0] + 1) && field[0][1] != '\0' && field[1][0] != '\0');
    bool ok = row != UINT32_MAX && place != UINT32_MAX && answer[0] != '\0' && strlen(answer) < BUSTER_SEMA_ANSWER_BYTES && labelled;
    if (!ok)
    {
        fprintf(stderr, "%s:%u: not a line of this file: %s\n", name, line, !labelled ? "it needs an issue and a slice" : "its matrix, row, place or answer");
    }
    for (uint32_t i = first + need - 1u; ok && i < fields; i += 1u)
    {
        const bool any = m->crossed && (!known || strcmp(answer, "accepted") == 0) && strcmp(field[i], "*") == 0;
        const uint32_t at = any ? 0u : (m->crossed ? sema_find_row(m, field[i]) : sema_find_place(m, field[i]));
        const SemaCell cell = {
            .matrix = matrix,
            .row = row,
            .place = m->crossed ? place : at,
            .other = m->crossed ? at : 0u,
        };
        const uint32_t index = at != UINT32_MAX ? sema_cell_index(cell) : UINT32_MAX;
        if (any)
        {
            ok = stars->count < BUSTER_SEMA_MAX_STARS;
            stars->star[ok ? stars->count++ : 0u] = (SemaStar){
                .first = cell,
                .answer = answer,
                .issue = known ? field[0] : "",
                .slice = known ? field[1] : "",
            };
        }
        else if (index == UINT32_MAX || out->answer[index].bytes[0] != '\0')
        {
            fprintf(stderr, "%s:%u: %s: %s\n", name, line, field[i], index == UINT32_MAX ? "not a row or place of the matrix" : "the cell has two lines");
            ok = false;
        }
        else
        {
            sema_store(out, index, answer, known ? field[0] : "", known ? field[1] : "");
        }
    }
    return ok;
}

// Gives the stars' answers to their cells. In KNOWN, where `right` has the right answers, only to those that have to be
// refused. False, with a message, for a star that has none.
static bool sema_apply_stars(const char* name, const SemaStars* stars, const SemaText* right, SemaList* out)
{
    bool ok = true;
    for (uint32_t i = 0u; i < stars->count; i += 1u)
    {
        const SemaStar* const star = &stars->star[i];
        const uint32_t first = sema_cell_index(star->first);
        uint32_t cells = 0u;
        for (uint32_t k = first; k < first + sema_matrices[star->first.matrix].row_count; k += 1u)
        {
            if (out->answer[k].bytes[0] == '\0' && (right == NULL || strcmp(right[k].bytes, "refused") == 0))
            {
                sema_store(out, k, star->answer, star->issue, star->slice);
                cells += 1u;
            }
        }
        if (cells == 0u)
        {
            fprintf(stderr, "%s: a `*` that stands for no cell: %s %s\n", name, sema_matrices[star->first.matrix].name, sema_row_name(&sema_matrices[star->first.matrix].rows[star->first.row]));
            ok = false;
        }
    }
    return ok;
}

// Reads EXPECTED from text, or KNOWN when `right` has the right answers. A line that starts with `//` or is empty is
// skipped, but EXPECTED has to name the tables that it was written from, and to answer every cell.
static bool sema_load(char* text, const char* name, const SemaText* right, SemaList* out)
{
    const uint32_t total = sema_matrix_base(BUSTER_SEMA_MATRICES);
    const bool known = right != NULL;
    char tables[64];
    snprintf(tables, sizeof(tables), "// tables %016llx", (unsigned long long)sema_digest());
    SemaStars* const stars = calloc(1u, sizeof(*stars));
    bool ok = stars != NULL && out->answer != NULL && out->issue != NULL && out->slice != NULL;
    bool current = known;
    uint32_t line_number = 0u;
    char* next = text;
    while (ok && next != NULL && *next != '\0')
    {
        char* const line = next;
        next = strchr(line, '\n');
        if (next != NULL)
        {
            *next = '\0';
            next += 1;
        }
        line_number += 1u;
        current = current || strcmp(line, tables) == 0;
        if (line[0] != '\0' && !sema_starts_with(line, "//"))
        {
            char* field[BUSTER_SEMA_MAX_FIELDS];
            const uint32_t fields = sema_split(line, field);
            ok = sema_load_line(name, line_number, field, fields, known, out, stars);
        }
    }
    if (ok && !current)
    {
        fprintf(stderr, "%s: written from other tables: run wf_sema --refresh\n", name);
        ok = false;
    }
    ok = ok && sema_apply_stars(name, stars, right, out);
    uint32_t missing = 0u;
    for (uint32_t i = 0u; ok && !known && i < total; i += 1u)
    {
        missing += out->answer[i].bytes[0] == '\0' ? 1u : 0u;
    }
    if (missing != 0u)
    {
        fprintf(stderr, "%s: %u cells have no line: run wf_sema --refresh\n", name, missing);
        ok = false;
    }
    free(stars);
    return ok;
}

static bool sema_load_path(const char* path, const SemaText* right, SemaList* out)
{
    size_t size = 0u;
    char* const text = (char*)sema_read(path, &size);
    if (text == NULL)
    {
        fprintf(stderr, "%s: cannot be read\n", path);
    }
    const bool ok = text != NULL && sema_load(text, path, right, out);
    free(text);
    return ok;
}

// Puts a second list's cells over the first's: `right` takes a cell out. False, with a message, if that one isn't there.
static bool sema_overlay(const char* name, const SemaList* over, SemaList* out)
{
    const uint32_t total = sema_matrix_base(BUSTER_SEMA_MATRICES);
    uint32_t idle = 0u;
    for (uint32_t i = 0u; i < total; i += 1u)
    {
        const bool takes = strcmp(over->answer[i].bytes, "right") == 0;
        idle += takes && out->answer[i].bytes[0] == '\0' ? 1u : 0u;
        if (over->answer[i].bytes[0] != '\0')
        {
            sema_store(out, i, takes ? "" : over->answer[i].bytes, over->issue[i].bytes, over->slice[i].bytes);
        }
    }
    if (idle != 0u)
    {
        fprintf(stderr, "%s: %u cells are `right` that no list before it has as wrong\n", name, idle);
    }
    return idle == 0u;
}

// Reads KNOWN: one file, or two with a comma between them.
static bool sema_load_known(const char* paths, const SemaText* right, SemaList* out)
{
    const char* const comma = strchr(paths, ',');
    char first[BUSTER_SEMA_PATH_BYTES];
    snprintf(first, sizeof(first), "%.*s", comma != NULL ? (int)(comma - paths) : (int)sizeof(first), paths);
    SemaList over = sema_list_new();
    const SemaList none = sema_list_new();
    bool ok = sema_load_path(first, right, &over) && none.answer != NULL && out->answer != NULL && sema_overlay(first, &over, out);
    sema_list_free(&over);
    over = none;
    ok = ok && (comma == NULL || (sema_load_path(comma + 1, right, &over) && sema_overlay(comma + 1, &over, out)));
    sema_list_free(&over);
    return ok;
}

// Whether a pick's names are `*`, `-` for a matrix without other rows, or in the tables.
static bool sema_pick_names(const SemaPick* pick)
{
    const uint32_t matrix = sema_find_matrix(pick->field[1]);
    const SemaMatrix* const m = matrix != UINT32_MAX ? &sema_matrices[matrix] : NULL;
    const bool side = strcmp(pick->field[0], "clang") == 0 || strcmp(pick->field[0], "gcc") == 0;
    const bool row = m != NULL && (strcmp(pick->field[2], "*") == 0 || sema_find_row(m, pick->field[2]) != UINT32_MAX);
    const bool place = m != NULL && (strcmp(pick->field[3], "*") == 0 || sema_find_place(m, pick->field[3]) != UINT32_MAX);
    const bool other = m != NULL && (m->crossed ? strcmp(pick->field[4], "*") == 0 || sema_find_row(m, pick->field[4]) != UINT32_MAX : strcmp(pick->field[4], "-") == 0);
    return side && row && place && other && pick->field[5][0] != '\0';
}

// Reads PICKS, whose text the picks keep.
static bool sema_load_picks(char* text, const char* name, SemaPicks* out)
{
    bool ok = text != NULL;
    uint32_t line_number = 0u;
    char* next = text;
    out->text = text;
    out->count = 0u;
    while (ok && next != NULL && *next != '\0')
    {
        char* const line = next;
        next = strchr(line, '\n');
        if (next != NULL)
        {
            *next = '\0';
            next += 1;
        }
        line_number += 1u;
        if (line[0] != '\0' && !sema_starts_with(line, "//"))
        {
            char* field[BUSTER_SEMA_MAX_FIELDS];
            const uint32_t fields = sema_split(line, field);
            SemaPick pick = {
                .line = line_number,
            };
            for (uint32_t i = 0u; i < 6u; i += 1u)
            {
                pick.field[i] = i < fields ? field[i] : "";
            }
            ok = fields == 6u && out->count < BUSTER_SEMA_MAX_PICKS && sema_pick_names(&pick);
            if (ok)
            {
                out->pick[out->count++] = pick;
            }
            else
            {
                fprintf(stderr, "%s:%u: not `clang|gcc MATRIX ROW PLACE OTHER REASON` with names of the tables\n", name, line_number);
            }
        }
    }
    return ok;
}

static bool sema_load_picks_path(const char* path, SemaPicks* out)
{
    size_t size = 0u;
    char* const text = (char*)sema_read(path, &size);
    if (text == NULL)
    {
        fprintf(stderr, "%s: cannot be read\n", path);
    }
    return sema_load_picks(text, path, out);
}

static bool sema_fits(const char* pattern, const char* name)
{
    return strcmp(pattern, "*") == 0 || strcmp(pattern, name) == 0;
}

// The right one of the answers `CLANG || GCC`, by the first pick that fits the cell. False without one.
static bool sema_pick(SemaPicks* picks, SemaCell cell, const char* answers, SemaText* out)
{
    const char* const bar = strstr(answers, BUSTER_SEMA_OR);
    const SemaMatrix* const m = &sema_matrices[cell.matrix];
    bool ok = bar == NULL;
    snprintf(out->bytes, sizeof(out->bytes), "%s", answers);
    for (uint32_t i = 0u; !ok && i < picks->count; i += 1u)
    {
        SemaPick* const pick = &picks->pick[i];
        const bool other = m->crossed ? sema_fits(pick->field[4], sema_row_name(&m->rows[cell.other])) : true;
        ok = strcmp(pick->field[1], m->name) == 0 && sema_fits(pick->field[2], sema_row_name(&m->rows[cell.row])) && sema_fits(pick->field[3], m->places[cell.place].name) && other;
        if (ok)
        {
            pick->used += 1u;
            const bool clang = strcmp(pick->field[0], "clang") == 0;
            snprintf(out->bytes, sizeof(out->bytes), "%.*s", clang ? (int)(bar - answers) : (int)sizeof(out->bytes), clang ? answers : bar + strlen(BUSTER_SEMA_OR));
        }
    }
    return ok;
}

static void sema_print_cell(FILE* file, SemaCell cell)
{
    const SemaMatrix* const m = &sema_matrices[cell.matrix];
    fprintf(file, "%s\t%s\t%s", m->name, sema_row_name(&m->rows[cell.row]), m->places[cell.place].name);
    if (m->crossed)
    {
        fprintf(file, "\t%s", sema_row_name(&m->rows[cell.other]));
    }
}

// Applies the picks to every cell of EXPECTED, in place. False, with a message, for a difference that no pick decides or a
// pick that decides none.
static bool sema_apply_picks(SemaPicks* picks, const char* name, SemaText* answers)
{
    const uint32_t total = sema_matrix_base(BUSTER_SEMA_MATRICES);
    uint32_t undecided = 0u;
    for (uint32_t i = 0u; i < total; i += 1u)
    {
        SemaText picked;
        const SemaCell cell = sema_cell_at(i);
        if (!sema_pick(picks, cell, answers[i].bytes, &picked))
        {
            undecided += 1u;
            if (undecided <= BUSTER_SEMA_MAX_REPORTS)
            {
                fprintf(stderr, "sema: no pick for ");
                sema_print_cell(stderr, cell);
                fprintf(stderr, ": %s\n", answers[i].bytes);
            }
        }
        answers[i] = picked;
    }
    uint32_t idle = 0u;
    for (uint32_t i = 0u; i < picks->count; i += 1u)
    {
        if (picks->pick[i].used == 0u)
        {
            fprintf(stderr, "%s:%u: decides nothing: remove it\n", name, picks->pick[i].line);
            idle += 1u;
        }
    }
    if (undecided != 0u)
    {
        fprintf(stderr, "sema: %u differences between clang and gcc without a pick in %s\n", undecided, name);
    }
    return undecided == 0u && idle == 0u;
}

// Whether two cells of one row and place stand on one line.
static bool sema_same_line(const SemaText* answers, const SemaList* labels, uint32_t i, uint32_t k)
{
    const bool answer = strcmp(answers[i].bytes, answers[k].bytes) == 0;
    return answer && (labels == NULL || (strcmp(labels->issue[i].bytes, labels->issue[k].bytes) == 0 && strcmp(labels->slice[i].bytes, labels->slice[k].bytes) == 0));
}

// The cell of [start, start + count) whose line ends in `*`, or UINT32_MAX. In EXPECTED that is the commonest answer's; in
// KNOWN, whose labels and right answers are given, that of the accepted cells if they are all that have to be refused.
static uint32_t sema_star_cell(const SemaText* answers, const bool* keep, const SemaList* labels, const SemaText* right, uint32_t start, uint32_t count)
{
    uint32_t result = UINT32_MAX;
    uint32_t most = 0u;
    for (uint32_t i = start; i < start + count; i += 1u)
    {
        uint32_t same = 0u;
        bool all = labels == NULL || strcmp(answers[i].bytes, "accepted") == 0;
        for (uint32_t k = start; k < start + count; k += 1u)
        {
            const bool line = keep[k] && sema_same_line(answers, labels, i, k);
            same += line ? 1u : 0u;
            all = all && (labels == NULL || line || strcmp(right[k].bytes, "refused") != 0);
        }
        if (keep[i] && all && same > most)
        {
            result = i;
            most = same;
        }
    }
    return result;
}

// Writes the cells that `keep` marks as EXPECTED's lines, or as KNOWN's when labels has their issues and slices and `right`
// the right answers.
static void sema_write_lines(FILE* file, const SemaText* answers, const bool* keep, const SemaList* labels, const SemaText* right)
{
    const uint32_t total = sema_matrix_base(BUSTER_SEMA_MATRICES);
    bool* const done = calloc(total, sizeof(bool));
    uint32_t start = 0u;
    while (done != NULL && start < total)
    {
        const SemaCell first = sema_cell_at(start);
        const SemaMatrix* const m = &sema_matrices[first.matrix];
        const uint32_t count = m->crossed ? m->row_count : m->place_count;
        const uint32_t star = m->crossed ? sema_star_cell(answers, keep, labels, right, start, count) : UINT32_MAX;
        for (uint32_t i = start; i < start + count; i += 1u)
        {
            if (keep[i] && !done[i])
            {
                const bool rest = star != UINT32_MAX && sema_same_line(answers, labels, star, i);
                if (labels != NULL)
                {
                    fprintf(file, "%s\t%s\t", labels->issue[i].bytes, labels->slice[i].bytes);
                }
                fprintf(file, "%s\t%s\t", m->name, sema_row_name(&m->rows[first.row]));
                if (m->crossed)
                {
                    fprintf(file, "%s\t", m->places[first.place].name);
                }
                fprintf(file, "%s", answers[i].bytes);
                for (uint32_t k = i; k < start + count; k += 1u)
                {
                    if (keep[k] && !done[k] && sema_same_line(answers, labels, i, k))
                    {
                        const SemaCell cell = sema_cell_at(k);
                        done[k] = true;
                        if (!rest)
                        {
                            fprintf(file, "\t%s", m->crossed ? sema_row_name(&m->rows[cell.other]) : m->places[cell.place].name);
                        }
                    }
                }
                fprintf(file, rest ? "\t*\n" : "\n");
            }
        }
        start += count;
    }
    free(done);
}

// ---------------------------------------------------------------------------------------------------------------
// The judge and the modes.

typedef enum SemaOutcome
{
    BUSTER_SEMA_ACCEPTED_RIGHT,
    BUSTER_SEMA_REFUSED_RIGHT,
    BUSTER_SEMA_WRONG_VALUE,
    BUSTER_SEMA_MISSING_REFUSAL,
    BUSTER_SEMA_FALSE_REFUSAL,
    BUSTER_SEMA_ABNORMAL_END,
    BUSTER_SEMA_BROKEN,
    BUSTER_SEMA_OUTCOMES,
} SemaOutcome;

static const char* const sema_outcome_names[BUSTER_SEMA_OUTCOMES] = {
    "accepted right",
    "refused right",
    "wrong value",
    "missing refusal",
    "false refusal",
    "abnormal end",
    "broken",
};

// What a driver's answer is, against the right one.
static SemaOutcome sema_outcome(const char* right, const char* got)
{
    const bool accepts = strcmp(right, "refused") != 0;
    SemaOutcome result;
    if (sema_starts_with(got, "broken") || got[0] == '\0')
    {
        result = BUSTER_SEMA_BROKEN;
    }
    else if (strcmp(right, got) == 0)
    {
        result = accepts ? BUSTER_SEMA_ACCEPTED_RIGHT : BUSTER_SEMA_REFUSED_RIGHT;
    }
    else if (!accepts)
    {
        result = BUSTER_SEMA_MISSING_REFUSAL;
    }
    else if (strcmp(got, "refused") == 0)
    {
        result = BUSTER_SEMA_FALSE_REFUSAL;
    }
    else
    {
        result = sema_starts_with(got, "ends: ") ? BUSTER_SEMA_ABNORMAL_END : BUSTER_SEMA_WRONG_VALUE;
    }
    return result;
}

typedef enum SemaVerdict
{
    BUSTER_SEMA_PASS,
    BUSTER_SEMA_KNOWN,
    BUSTER_SEMA_NEW,
    BUSTER_SEMA_FIXED,
    BUSTER_SEMA_CHANGED,
    BUSTER_SEMA_VERDICTS,
} SemaVerdict;

// The verdict on an outcome: `known` is the wrong answer that KNOWN lists for the cell, or empty.
static SemaVerdict sema_verdict(SemaOutcome outcome, const char* got, const char* known)
{
    const bool right = outcome == BUSTER_SEMA_ACCEPTED_RIGHT || outcome == BUSTER_SEMA_REFUSED_RIGHT;
    SemaVerdict result;
    if (known[0] == '\0' || outcome == BUSTER_SEMA_BROKEN)
    {
        result = right ? BUSTER_SEMA_PASS : BUSTER_SEMA_NEW;
    }
    else
    {
        const SemaVerdict listed = strcmp(known, got) == 0 ? BUSTER_SEMA_KNOWN : BUSTER_SEMA_CHANGED;
        result = right ? BUSTER_SEMA_FIXED : listed;
    }
    return result;
}

static void sema_report_cell(SemaCell cell, SemaVerdict verdict, SemaOutcome outcome, const char* right, const char* got, const SemaList* known, bool with_unit)
{
    static char unit[BUSTER_SEMA_UNIT_BYTES];
    const uint32_t index = sema_cell_index(cell);
    printf("sema: %s: ", sema_outcome_names[outcome]);
    sema_print_cell(stdout, cell);
    printf(": got %s, right is %s\n", got, right);
    if (verdict == BUSTER_SEMA_FIXED)
    {
        printf("sema: that is no failure any more: remove the cell from %s's lines\n", known->issue[index].bytes);
    }
    else if (verdict == BUSTER_SEMA_CHANGED)
    {
        printf("sema: %s lists it as wrong in another way: %s\n", known->issue[index].bytes, known->answer[index].bytes);
    }
    if (with_unit && verdict != BUSTER_SEMA_FIXED && sema_unit(cell, unit, sizeof(unit)))
    {
        const char* const place = unit + strlen(sema_matrices[cell.matrix].head);
        printf("%s", sema_matrices[cell.matrix].runs ? unit : place);
    }
}

// The counts by matrix, and the known failures by slice.
static void sema_report_counts(const uint32_t count[BUSTER_SEMA_MATRICES][BUSTER_SEMA_OUTCOMES], const SemaList* known, const SemaVerdict* verdicts, const SemaOutcome* outcomes)
{
    printf("%-10s", "sema");
    for (uint32_t k = 0u; k < BUSTER_SEMA_OUTCOMES; k += 1u)
    {
        printf("  %15s", sema_outcome_names[k]);
    }
    printf("\n");
    for (uint32_t i = 0u; i < BUSTER_SEMA_MATRICES; i += 1u)
    {
        printf("%-10s", sema_matrices[i].name);
        for (uint32_t k = 0u; k < BUSTER_SEMA_OUTCOMES; k += 1u)
        {
            printf("  %15u", count[i][k]);
        }
        printf("\n");
    }
    const uint32_t total = sema_matrix_base(BUSTER_SEMA_MATRICES);
    const char* slice[BUSTER_SEMA_MAX_SLICES];
    uint32_t slices = 0u;
    for (uint32_t i = 0u; i < total; i += 1u)
    {
        bool seen = verdicts[i] != BUSTER_SEMA_KNOWN;
        for (uint32_t k = 0u; k < slices && !seen; k += 1u)
        {
            seen = strcmp(slice[k], known->slice[i].bytes) == 0;
        }
        if (!seen && slices < BUSTER_SEMA_MAX_SLICES)
        {
            slice[slices++] = known->slice[i].bytes;
        }
    }
    for (uint32_t k = 0u; k < slices; k += 1u)
    {
        uint32_t by_outcome[BUSTER_SEMA_OUTCOMES] = { 0 };
        for (uint32_t i = 0u; i < total; i += 1u)
        {
            by_outcome[outcomes[i]] += verdicts[i] == BUSTER_SEMA_KNOWN && strcmp(slice[k], known->slice[i].bytes) == 0 ? 1u : 0u;
        }
        printf("known, %s: %u wrong values, %u missing refusals, %u false refusals, %u abnormal ends\n", slice[k], by_outcome[BUSTER_SEMA_WRONG_VALUE], by_outcome[BUSTER_SEMA_MISSING_REFUSAL], by_outcome[BUSTER_SEMA_FALSE_REFUSAL], by_outcome[BUSTER_SEMA_ABNORMAL_END]);
    }
}

// Judges the driver: the counts, then the cells that fail, so that they are the end of a log. With list, prints the lines that
// KNOWN lacks instead: a new wrong cell with `?` for its issue and slice, and `right` for a listed one that is.
static int sema_check(const SemaDriver* driver, const char* expected_path, const char* picks_path, const char* known_path, uint32_t jobs, bool list)
{
    const uint32_t total = sema_matrix_base(BUSTER_SEMA_MATRICES);
    SemaList expected = sema_list_new();
    SemaList known = sema_list_new();
    SemaPicks* const picks = calloc(1u, sizeof(*picks));
    SemaVerdict* const verdicts = calloc(total, sizeof(*verdicts));
    SemaOutcome* const outcomes = calloc(total, sizeof(*outcomes));
    bool* const wrong = calloc(total, sizeof(*wrong));
    const bool memory = picks != NULL && verdicts != NULL && outcomes != NULL && wrong != NULL;
    const bool loaded = memory && sema_load_path(expected_path, NULL, &expected) && sema_load_picks_path(picks_path, picks) && sema_apply_picks(picks, picks_path, expected.answer) && (known_path == NULL || sema_load_known(known_path, expected.answer, &known));
    SemaText* const got = loaded ? sema_run(driver, jobs, expected.answer, false) : NULL;
    uint32_t count[BUSTER_SEMA_MATRICES][BUSTER_SEMA_OUTCOMES] = { 0 };
    uint32_t by_verdict[BUSTER_SEMA_VERDICTS] = { 0 };
    uint32_t reports = 0u;
    for (uint32_t i = 0u; got != NULL && i < total; i += 1u)
    {
        const SemaCell cell = sema_cell_at(i);
        outcomes[i] = sema_outcome(expected.answer[i].bytes, got[i].bytes);
        verdicts[i] = sema_verdict(outcomes[i], got[i].bytes, known.answer[i].bytes);
        count[cell.matrix][outcomes[i]] += 1u;
        by_verdict[verdicts[i]] += 1u;
        wrong[i] = verdicts[i] != BUSTER_SEMA_PASS && verdicts[i] != BUSTER_SEMA_KNOWN;
        if (list && verdicts[i] == BUSTER_SEMA_FIXED)
        {
            snprintf(got[i].bytes, sizeof(got[i].bytes), "right");
        }
        else if (list && known.issue[i].bytes[0] == '\0')
        {
            sema_store(&known, i, "", "?", "?");
        }
    }
    if (got != NULL && list)
    {
        sema_write_lines(stdout, got, wrong, &known, expected.answer);
    }
    else if (got != NULL)
    {
        sema_report_counts(count, &known, verdicts, outcomes);
        for (uint32_t i = 0u; i < total; i += 1u)
        {
            reports += wrong[i] ? 1u : 0u;
            if (wrong[i] && reports <= BUSTER_SEMA_MAX_REPORTS)
            {
                sema_report_cell(sema_cell_at(i), verdicts[i], outcomes[i], expected.answer[i].bytes, got[i].bytes, &known, reports <= BUSTER_SEMA_MAX_REPORTS / 3u);
            }
        }
        printf("sema: %u cells: %u right, %u known failures, %u new failures, %u known failures now right, %u wrong in another way\n", total, by_verdict[BUSTER_SEMA_PASS], by_verdict[BUSTER_SEMA_KNOWN], by_verdict[BUSTER_SEMA_NEW], by_verdict[BUSTER_SEMA_FIXED], by_verdict[BUSTER_SEMA_CHANGED]);
    }
    free(picks != NULL ? picks->text : NULL);
    free(picks);
    free(verdicts);
    free(outcomes);
    free(wrong);
    sema_list_free(&expected);
    sema_list_free(&known);
    return got != NULL && (list || reports == 0u) ? 0 : 1;
}

// The first line of `cc --version`, in dst.
static void sema_version(const char* cc, char* dst, uint32_t cap)
{
    char command[BUSTER_SEMA_PATH_BYTES];
    snprintf(command, sizeof(command), "'%s' --version", cc);
    dst[0] = '\0';
    FILE* const pipe = popen(command, "r");
    if (pipe != NULL)
    {
        if (fgets(dst, (int)cap, pipe) == NULL)
        {
            dst[0] = '\0';
        }
        (void)pclose(pipe);
    }
    dst[strcspn(dst, "\n")] = '\0';
}

// A reference compiler's answers. A program has to print the same at -O0 and -O2 and where undefined behaviour ends it.
static SemaText* sema_reference(const char* path, const char* clang, const char* expected, uint32_t jobs)
{
    static const char* const flags[3][2] = {
        { "-O0", "-O0" },
        { "-O2", "-O2" },
        { "-fsanitize=undefined", "-fno-sanitize-recover=all" },
    };
    const uint32_t total = sema_matrix_base(BUSTER_SEMA_MATRICES);
    SemaText* result = NULL;
    for (uint32_t k = 0u; k < BUSTER_SEMA_COUNT(flags) && (k == 0u || result != NULL); k += 1u)
    {
        const SemaDriver driver = {
            .path = path,
            .arguments = { flags[k][0], flags[k][1] },
            .argument_count = 2u,
            .linker = clang,
            .link_argument = k == 2u ? flags[k][0] : NULL,
            .expected = expected,
        };
        SemaText* const answers = sema_run(&driver, jobs, NULL, k != 0u);
        for (uint32_t i = 0u; k != 0u && answers != NULL && i < total; i += 1u)
        {
            if (sema_matrices[sema_cell_at(i).matrix].runs && strcmp(answers[i].bytes, result[i].bytes) != 0)
            {
                snprintf(result[i].bytes, sizeof(result[i].bytes), "broken: with %s: %.100s", flags[k][0], answers[i].bytes);
            }
        }
        result = k == 0u ? answers : (answers != NULL ? result : NULL);
    }
    return result;
}

// Whether a reference compiler's answer can be frozen: there is one, and its program ended well and answered the same twice.
static bool sema_usable(const char* answer)
{
    return answer[0] != '\0' && !sema_starts_with(answer, "ends: ") && !sema_starts_with(answer, "broken") && strcmp(answer, "unsteady") != 0;
}

static int sema_refresh(const char* clang, const char* gcc, const char* path, const char* picks_path, uint32_t jobs)
{
    const uint32_t total = sema_matrix_base(BUSTER_SEMA_MATRICES);
    SemaText* const a = sema_reference(clang, clang, path, jobs);
    const SemaText* const b = a != NULL ? sema_reference(gcc, clang, path, jobs) : NULL;
    bool* const keep = calloc(total, sizeof(*keep));
    SemaText* const picked = calloc(total, sizeof(*picked));
    SemaPicks* const picks = calloc(1u, sizeof(*picks));
    uint32_t broken = 0u;
    uint32_t split = 0u;
    for (uint32_t i = 0u; b != NULL && keep != NULL && picked != NULL && i < total; i += 1u)
    {
        keep[i] = true;
        const bool fits = strlen(a[i].bytes) + strlen(b[i].bytes) + sizeof(BUSTER_SEMA_OR) <= sizeof(a[i].bytes);
        const bool bad = !sema_usable(a[i].bytes) || !sema_usable(b[i].bytes) || !fits;
        if (bad)
        {
            broken += 1u;
            if (broken <= BUSTER_SEMA_MAX_REPORTS)
            {
                printf("sema: no answer for ");
                sema_print_cell(stdout, sema_cell_at(i));
                printf(": clang %s, gcc %s\n", a[i].bytes, b[i].bytes);
            }
        }
        else if (strcmp(a[i].bytes, b[i].bytes) != 0)
        {
            const size_t n = strlen(a[i].bytes);
            split += 1u;
            snprintf(a[i].bytes + n, sizeof(a[i].bytes) - n, BUSTER_SEMA_OR "%s", b[i].bytes);
        }
        picked[i] = a[i];
    }
    const bool complete = b != NULL && keep != NULL && picked != NULL && picks != NULL && broken == 0u;
    FILE* const file = complete ? fopen(path, "wb") : NULL;
    if (file != NULL)
    {
        char version[2][256];
        sema_version(clang, version[0], sizeof(version[0]));
        sema_version(gcc, version[1], sizeof(version[1]));
        fprintf(file, "// What clang and gcc make of every cell of src/tests/compiler/sema_cells.c, written by wf_sema --refresh from:\n// %s\n// %s\n", version[0], version[1]);
        fprintf(file, "// MATRIX ROW ANSWER PLACE..., or MATRIX ROW PLACE ANSWER OTHER_ROW... where rows are crossed, `*` for the other rows not\n// named. `CLANG || GCC`: they differ, and picks.tsv says which is right.\n");
        fprintf(file, "// tables %016llx\n", (unsigned long long)sema_digest());
        sema_write_lines(file, a, keep, NULL, NULL);
    }
    const bool written = file != NULL && fclose(file) == 0;
    const bool decided = written && sema_load_picks_path(picks_path, picks) && sema_apply_picks(picks, picks_path, picked);
    printf("sema: %u cells, %u differences, %u without an answer: %s %s%s\n", total, split, broken, path, written ? "written" : "not written", written && !decided ? ", but the picks don't fit it" : "");
    free(picks != NULL ? picks->text : NULL);
    free(picks);
    free(keep);
    free(picked);
    return written && decided ? 0 : 1;
}

// Select one source and the same destination in a real convert cell. Keep its operand, wrapper and
// value set. convert.c still supplies the other side of the call and reads the bytes of the result.
static bool sema_abi_unit(uint32_t number, char* unit, uint32_t cap)
{
    const GenAbiCase choice = gen_abi_case(number);
    const GenAbiType* const type = &gen_abi_types[choice.type];
    const uint32_t index = sema_find_matrix("convert");
    const SemaMatrix* const m = index != UINT32_MAX ? &sema_matrices[index] : NULL;
    const uint32_t row = m != NULL ? sema_find_row(m, gen_abi_forms[choice.form].operand) : UINT32_MAX;
    const uint32_t place = m != NULL ? sema_find_place(m, gen_abi_places[choice.place].column) : UINT32_MAX;
    bool ok = row != UINT32_MAX && place != UINT32_MAX;
    if (ok)
    {
        const SemaRow* const r = &m->rows[row];
        SemaBuffer out = { .bytes = unit, .cap = cap };
        sema_expand(&out, m->head, r, r);
        char select[256];
        const int n = snprintf(select, sizeof(select),
                               "_Static_assert(_Generic((%s_t)0, %s: 1, default: 0), \"convert.h type\");\n"
                               "#undef TYPES\n#define TYPES(X) X(%s)\n#undef EACH\n#define EACH(X, from) X(from, %s)\n",
                               type->tag, type->spelling, type->tag, type->tag);
        ok = n > 0 && (size_t)n < sizeof(select);
        if (ok)
        {
            sema_put(&out, select, (size_t)n);
            sema_expand(&out, m->places[place].text, r, r);
            ok = out.used < cap;
        }
    }
    return ok;
}

// A standalone, unscaled witness. Keep the opt-in cases outside the numbered matrices and
// their digest. Verify the type restored on exit as well as printing the reads in order.
static bool sema_scope_unit(uint32_t number, char* unit, uint32_t cap)
{
    uint8_t draws[GEN_SCOPE_DRAWS] = { 0 };
    (void)gen_scope_prefix(draws, number);
    GenScopeCase row;
    bool ok = gen_scope_case(&row, draws);
    if (ok)
    {
        const char* const start = row.slot == 0 ? "static unsigned long give(void) { " :
                                                "static void take(unsigned long v) { printf(\"%lu\\n\", v); }\nint main(void) { ";
        const char* const end = row.slot == 0 ? "return trace; }\nint main(void) { printf(\"%lu\\n\", give()); " : "take(trace); ";
        const int n = snprintf(unit, cap, "int printf(const char *, ...);\n%s%s"
                               "_Static_assert(_Generic(&x, T *: 1, default: 0), \"outer type\"); %sreturn 0; }\n",
                               start, row.text, end);
        ok = n > 0 && (uint32_t)n < cap;
    }
    return ok;
}

static bool sema_pp_unit(uint32_t number, char* unit, uint32_t cap)
{
    uint8_t draws[GEN_PP_DRAWS] = { 0 };
    (void)gen_pp_prefix(draws, number);
    GenPpCase row;
    bool ok = gen_pp_case(&row, draws);
    if (ok)
    {
        const char* const type = gen_abi_types[gen_scope_types[draws[GEN_PP_TYPE]]].spelling;
        const char* const start = row.slot == 0 ? "static unsigned long give(void) { " :
                                                  "static void take(unsigned long v) { printf(\"%lu\\n\", v); }\nint main(void) { ";
        const char* const end = row.slot == 0 ? "return trace; }\nint main(void) { printf(\"%lu\\n\", give()); " : "take(trace); ";
        const int n = snprintf(unit, cap, "int printf(const char *, ...);\n%s%s"
                               "_Static_assert(_Generic((T)0, %s: 1, default: 0), \"pp type\"); %sreturn 0; }\n",
                               start, row.text, type, end);
        ok = n > 0 && (uint32_t)n < cap;
    }
    return ok;
}

static bool sema_batch_unit(uint32_t number, char* unit, uint32_t cap)
{
    uint8_t draws[GEN_BATCH_DRAWS] = { 0 };
    (void)gen_batch_prefix(draws, number);
    GenBatchCase row;
    bool ok = gen_batch_case(&row, draws);
    if (ok)
    {
        const char* const type = gen_abi_types[gen_scope_types[draws[GEN_BATCH_TYPE]]].spelling;
        const char* const start = row.slot == 0 ? "static unsigned long give(void) { " :
                                                  "static void take(unsigned long v) { printf(\"%lu\\n\", v); }\nint main(void) { ";
        const char* const end = row.slot == 0 ? "return trace; }\nint main(void) { printf(\"%lu\\n\", give()); " : "take(trace); ";
        const int n = snprintf(unit, cap, "int printf(const char *, ...);\n%s%s%s"
                               "_Static_assert(_Generic((T)0, %s: 1, default: 0), \"batch type\"); %sreturn 0; }\n",
                               gen_batch_scenarios[row.scenario].target_prologue, start, row.text, type, end);
        ok = n > 0 && (uint32_t)n < cap;
    }
    return ok;
}

static bool sema_num_unit(uint32_t number, char* unit, uint32_t cap)
{
    uint8_t draws[GEN_NUM_DRAWS] = { 0 };
    (void)gen_num_prefix(draws, number);
    GenNumCase row;
    bool ok = gen_num_case(&row, draws);
    if (ok)
    {
        const uint32_t type_id = draws[GEN_NUM_TYPE];
        const char* const type = gen_abi_types[type_id].spelling;
        const char* const ext = (type_id == GEN_ABI_INT128 || type_id == GEN_ABI_UINT128) ? "__extension__ " : "";
        const char* const start = row.slot == 0 ? "static unsigned long give(void) { " :
                                                  "static void take(unsigned long v) { printf(\"%lu\\n\", v); }\nint main(void) { ";
        const char* const end = row.slot == 0 ? "return trace; }\nint main(void) { printf(\"%lu\\n\", give()); " : "take(trace); ";
        const int n = snprintf(unit, cap,
                               "typedef __SIZE_TYPE__ size_t;\nvoid *memcpy(void *, const void *, size_t);\nint printf(const char *, ...);\n"
                               "%s%s%s_Static_assert(_Generic((T)0, %s: 1, default: 0), \"num type\"); %sreturn 0; }\n",
                               start, row.text, ext, type, end);
        ok = n > 0 && (uint32_t)n < cap;
    }
    return ok;
}

static bool sema_limit_unit(uint32_t number, char* unit, uint32_t cap)
{
    uint8_t draws[GEN_LIMIT_DRAWS] = { 0 };
    (void)gen_limit_prefix(draws, number);
    GenLimitCase* const row = calloc(1, sizeof(GenLimitCase));
    bool ok = row != NULL && gen_limit_case(row, draws);
    if (ok)
    {
        const char* const start = row->slot == 0 ? "static unsigned long give(void) { " :
                                                   "static void take(unsigned long v) { printf(\"%lu\\n\", v); }\nint main(void) { ";
        const char* const end = row->slot == 0 ? "return trace; }\nint main(void) { printf(\"%lu\\n\", give()); " : "take(trace); ";
        const int n = snprintf(unit, cap, "int printf(const char *, ...);\n%s%s%s%sreturn 0; }\n",
                               row->prologue, start, row->body, end);
        ok = n > 0 && (uint32_t)n < cap;
    }
    free(row);
    return ok;
}

static bool sema_batch_first_line(const char* log, char* dst, size_t cap)
{
    size_t size = 0;
    char* const text = (char*)sema_read(log, &size);
    bool found = false;
    dst[0] = '\0';
    if (text != NULL)
    {
        const char* p = text;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        {
            p += 1;
        }
        const size_t len = strcspn(p, "\r\n");
        if (len > 0)
        {
            snprintf(dst, cap, "%.*s", (int)(len < cap - 1 ? len : cap - 1), p);
            found = true;
        }
        free(text);
    }
    return found;
}

static bool sema_batch_case_check(const SemaDriver* driver, const char* work_dir, uint32_t number, char* reason, size_t cap)
{
    char src_root[BUSTER_SEMA_PATH_BYTES];
    char alone_dir[BUSTER_SEMA_PATH_BYTES];
    char batch_dir[BUSTER_SEMA_PATH_BYTES];
    char target_c[BUSTER_SEMA_PATH_BYTES];
    char alone_obj[BUSTER_SEMA_PATH_BYTES];
    char batch_obj[BUSTER_SEMA_PATH_BYTES];
    char alone_dep[BUSTER_SEMA_PATH_BYTES];
    char batch_dep[BUSTER_SEMA_PATH_BYTES];
    char pre_obj[BUSTER_SEMA_PATH_BYTES];
    char pre_dep[BUSTER_SEMA_PATH_BYTES];
    char log[BUSTER_SEMA_PATH_BYTES];
    char program[BUSTER_SEMA_PATH_BYTES];
    char unit[BUSTER_SEMA_UNIT_BYTES];
    uint8_t draws[GEN_BATCH_DRAWS] = { 0 };
    (void)gen_batch_prefix(draws, number);
    GenBatchCase row;
    reason[0] = '\0';
    bool ok = gen_batch_case(&row, draws) && sema_batch_unit(number, unit, sizeof(unit));
    if (ok)
    {
        const int n0 = snprintf(src_root, sizeof(src_root), "%s/batch_src", work_dir);
        const int n1 = snprintf(alone_dir, sizeof(alone_dir), "%s/alone", work_dir);
        const int n2 = snprintf(batch_dir, sizeof(batch_dir), "%s/batch", work_dir);
        const int n3 = snprintf(target_c, sizeof(target_c), "%s/batch_src/cur/target.c", work_dir);
        const int n4 = snprintf(alone_obj, sizeof(alone_obj), "%s/alone/target.o", work_dir);
        const int n5 = snprintf(batch_obj, sizeof(batch_obj), "%s/batch/target.o", work_dir);
        const int n6 = snprintf(alone_dep, sizeof(alone_dep), "%s/alone/target.d", work_dir);
        const int n7 = snprintf(batch_dep, sizeof(batch_dep), "%s/batch/target.d", work_dir);
        const int n8 = snprintf(pre_obj, sizeof(pre_obj), "%s/batch/pre.o", work_dir);
        const int n9 = snprintf(pre_dep, sizeof(pre_dep), "%s/batch/pre.d", work_dir);
        const int n10 = snprintf(log, sizeof(log), "%s/batch.txt", work_dir);
        const int n11 = snprintf(program, sizeof(program), "%s/batch.x", work_dir);
        ok = n0 > 0 && (size_t)n0 < sizeof(src_root) &&
             n1 > 0 && (size_t)n1 < sizeof(alone_dir) &&
             n2 > 0 && (size_t)n2 < sizeof(batch_dir) &&
             n3 > 0 && (size_t)n3 < sizeof(target_c) &&
             n4 > 0 && (size_t)n4 < sizeof(alone_obj) &&
             n5 > 0 && (size_t)n5 < sizeof(batch_obj) &&
             n6 > 0 && (size_t)n6 < sizeof(alone_dep) &&
             n7 > 0 && (size_t)n7 < sizeof(batch_dep) &&
             n8 > 0 && (size_t)n8 < sizeof(pre_obj) &&
             n9 > 0 && (size_t)n9 < sizeof(pre_dep) &&
             n10 > 0 && (size_t)n10 < sizeof(log) &&
             n11 > 0 && (size_t)n11 < sizeof(program) &&
             gen_batch_mkdir(work_dir) && gen_batch_mkdir(alone_dir) && gen_batch_mkdir(batch_dir) &&
             gen_batch_write_tree(src_root, row.scenario) && gen_batch_write_file(target_c, unit);
        if (!ok)
        {
            snprintf(reason, cap, "cannot set up batch workspace");
        }
    }
    if (ok)
    {
        (void)unlink(alone_obj);
        (void)unlink(alone_dep);
        (void)unlink(batch_obj);
        (void)unlink(batch_dep);
        (void)unlink(pre_obj);
        (void)unlink(pre_dep);
        char fpaths[8][128];
        char* fargv[24];
        const uint32_t fn = gen_batch_flags_argv(row.flags, false, "../batch_src", fpaths, fargv);
        const char* argv[BUSTER_SEMA_MAX_ARGUMENTS + 32];
        uint32_t argc = 0;
        argv[argc++] = driver->path;
        for (uint32_t i = 0; i < driver->argument_count; i += 1)
        {
            argv[argc++] = driver->arguments[i];
        }
        for (uint32_t i = 0; i < fn; i += 1)
        {
            argv[argc++] = fargv[i];
        }
        argv[argc++] = "-c";
        argv[argc++] = "../batch_src/cur/target.c";
        argv[argc] = NULL;
        const int alone_status = sema_spawn_in(alone_dir, argv, log, BUSTER_SEMA_TIMEOUT_SECONDS);
        if (alone_status != 0)
        {
            char line[256];
            (void)sema_batch_first_line(log, line, sizeof(line));
            snprintf(reason, cap, "alone failed (status 0x%x)%s%s", (unsigned)alone_status, line[0] != '\0' ? ": " : "", line);
            ok = false;
        }
        else if (!gen_batch_check_object(alone_obj, "alone object", reason, cap) ||
                 (row.flags == 3 && !gen_batch_check_depfile(alone_dep, "alone depfile", reason, cap)))
        {
            ok = false;
        }
        if (ok)
        {
            char ppaths[8][128];
            char* pargv[24];
            const uint32_t pn = gen_batch_flags_argv(row.flags, true, "../batch_src", ppaths, pargv);
            uint32_t pac = 0;
            argv[pac++] = driver->path;
            for (uint32_t i = 0; i < driver->argument_count; i += 1)
            {
                argv[pac++] = driver->arguments[i];
            }
            for (uint32_t i = 0; i < pn; i += 1)
            {
                argv[pac++] = pargv[i];
            }
            argv[pac++] = "-c";
            argv[pac++] = "../batch_src/pre/pre.c";
            argv[pac++] = "-o";
            argv[pac++] = "target.o";
            argv[pac] = NULL;
            const int pre_status = sema_spawn_in(batch_dir, argv, log, BUSTER_SEMA_TIMEOUT_SECONDS);
            if (pre_status != 0)
            {
                char line[256];
                (void)sema_batch_first_line(log, line, sizeof(line));
                snprintf(reason, cap, "pre-flags failed (status 0x%x)%s%s", (unsigned)pre_status, line[0] != '\0' ? ": " : "", line);
                ok = false;
            }
            else if (!gen_batch_check_object(batch_obj, "stale predecessor object", reason, cap) ||
                     (row.flags == 3 && !gen_batch_check_depfile(batch_dep, "stale predecessor depfile", reason, cap)))
            {
                ok = false;
            }
        }
        if (ok)
        {
            (void)unlink(pre_obj);
            (void)unlink(pre_dep);
            uint32_t bac = 0;
            argv[bac++] = driver->path;
            for (uint32_t i = 0; i < driver->argument_count; i += 1)
            {
                argv[bac++] = driver->arguments[i];
            }
            for (uint32_t i = 0; i < fn; i += 1)
            {
                argv[bac++] = fargv[i];
            }
            argv[bac++] = "-c";
            argv[bac++] = "../batch_src/pre/pre.c";
            argv[bac++] = "../batch_src/cur/target.c";
            argv[bac] = NULL;
            const int batch_status = sema_spawn_in(batch_dir, argv, log, BUSTER_SEMA_TIMEOUT_SECONDS);
            if (batch_status != 0)
            {
                char line[256];
                (void)sema_batch_first_line(log, line, sizeof(line));
                snprintf(reason, cap, "batch failed (status 0x%x)%s%s", (unsigned)batch_status, line[0] != '\0' ? ": " : "", line);
                ok = false;
            }
        }
        if (ok)
        {
            char obj_reason[256] = "";
            char dep_reason[256] = "";
            char want[32];
            SemaText got = { { 0 } };
            snprintf(want, sizeof(want), "%u", row.expected);
            const bool pre_ok = gen_batch_check_object(pre_obj, "predecessor object", obj_reason, sizeof(obj_reason)) &&
                                (row.flags != 3 || gen_batch_check_depfile(pre_dep, "predecessor depfile", obj_reason, sizeof(obj_reason)));
            const bool same_obj = pre_ok && gen_batch_compare_files(alone_obj, batch_obj, "object", obj_reason, sizeof(obj_reason));
            const bool same_dep = row.flags != 3 || gen_batch_compare_files(alone_dep, batch_dep, "depfile", dep_reason, sizeof(dep_reason));
            sema_run_program(driver, batch_obj, NULL, program, log, &got);
            const bool same_val = strcmp(got.bytes, want) == 0;
            ok = same_obj && same_dep && same_val;
            if (!ok)
            {
                if (!same_obj && !same_val)
                {
                    snprintf(reason, cap, "%s; got %s, want %s", obj_reason, got.bytes, want);
                }
                else if (!same_obj)
                {
                    snprintf(reason, cap, "%s", obj_reason);
                }
                else if (!same_dep)
                {
                    snprintf(reason, cap, "%s", dep_reason);
                }
                else
                {
                    snprintf(reason, cap, "got %s, want %s", got.bytes, want);
                }
            }
        }
    }
    return ok;
}

static bool sema_parse_range(const char* text, uint32_t* first, uint32_t* last)
{
    char* end = NULL;
    const unsigned long a = strtoul(text, &end, 10);
    unsigned long b = a;
    bool ok = text[0] >= '0' && text[0] <= '9' && a >= 1 && a <= UINT32_MAX;
    if (ok && end[0] == '.' && end[1] == '.')
    {
        char* end2 = NULL;
        b = strtoul(end + 2, &end2, 10);
        ok = end[2] >= '0' && end[2] <= '9' && *end2 == '\0' && b >= a && b <= UINT32_MAX;
    }
    else
    {
        ok = ok && *end == '\0';
    }
    if (ok)
    {
        *first = (uint32_t)a;
        *last = (uint32_t)b;
    }
    return ok;
}

static int sema_batch_check(const SemaDriver* driver, const char* range_text, uint32_t jobs)
{
    uint32_t first = 0;
    uint32_t last = 0;
    bool ok = sema_parse_range(range_text, &first, &last);
    if (!ok)
    {
        fprintf(stderr, "sema: bad case range `%s`\n", range_text);
    }
    const uint32_t count = ok ? last - first + 1 : 0;
    char dir[] = "/tmp/wf_sema.XXXXXX";
    const bool made = ok && mkdtemp(dir) != NULL;
    SemaText* const reasons = made ? mmap(NULL, (size_t)count * sizeof(SemaText), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0) : MAP_FAILED;
    ok = made && reasons != MAP_FAILED;
    const uint32_t workers = ok && jobs < count ? jobs : (ok ? count : 0);
    pid_t pids[BUSTER_SEMA_MAX_JOBS] = { 0 };
    uint32_t launched = 0;
    for (uint32_t j = 0; ok && j < workers; j += 1)
    {
        pids[j] = fork();
        if (pids[j] == 0)
        {
            char work[BUSTER_SEMA_PATH_BYTES];
            snprintf(work, sizeof(work), "%s/j%u", dir, j);
            for (uint32_t idx = j; idx < count; idx += workers)
            {
                char reason[BUSTER_SEMA_ANSWER_BYTES];
                if (!sema_batch_case_check(driver, work, first + idx, reason, sizeof(reason)))
                {
                    snprintf(reasons[idx].bytes, sizeof(reasons[idx].bytes), "%s", reason[0] != '\0' ? reason : "failed");
                }
            }
            _exit(0);
        }
        if (pids[j] > 0)
        {
            launched += 1;
        }
        else
        {
            ok = false;
        }
    }
    for (uint32_t j = 0; j < launched; j += 1)
    {
        int status = -1;
        ok = waitpid(pids[j], &status, 0) == pids[j] && status == 0 && ok;
    }
    uint32_t wrong = 0;
    if (ok)
    {
        for (uint32_t idx = 0; idx < count; idx += 1)
        {
            if (reasons[idx].bytes[0] != '\0')
            {
                wrong += 1;
                if (wrong <= BUSTER_SEMA_MAX_REPORTS)
                {
                    uint8_t draws[GEN_BATCH_DRAWS] = { 0 };
                    (void)gen_batch_prefix(draws, first + idx);
                    printf("sema batch-v1: case %u (%s, flags %u): %s\n",
                           first + idx, gen_batch_scenarios[draws[GEN_BATCH_SCENARIO]].name, (unsigned)draws[GEN_BATCH_FLAGS], reasons[idx].bytes);
                }
            }
        }
        printf("sema batch-v1: %u cases: %u right, %u wrong\n", count, count - wrong, wrong);
    }
    if (reasons != MAP_FAILED)
    {
        (void)munmap(reasons, (size_t)count * sizeof(SemaText));
    }
    if (made)
    {
        sema_remove_dir(dir, 4);
    }
    return ok && wrong == 0 ? 0 : 1;
}

static bool sema_limit_case_check(const SemaDriver* driver, const char* work_dir, uint32_t number, char* reason, size_t cap)
{
    char src_dir[BUSTER_SEMA_PATH_BYTES];
    char out_dir[BUSTER_SEMA_PATH_BYTES];
    char target_c[BUSTER_SEMA_PATH_BYTES];
    char ref_o[BUSTER_SEMA_PATH_BYTES];
    char ref_d[BUSTER_SEMA_PATH_BYTES];
    char target_o[BUSTER_SEMA_PATH_BYTES];
    char target_d[BUSTER_SEMA_PATH_BYTES];
    char log[BUSTER_SEMA_PATH_BYTES];
    char program[BUSTER_SEMA_PATH_BYTES];
    char unit[BUSTER_SEMA_UNIT_BYTES];
    uint8_t draws[GEN_LIMIT_DRAWS] = { 0 };
    (void)gen_limit_prefix(draws, number);
    GenLimitCase* const row = calloc(1, sizeof(GenLimitCase));
    reason[0] = '\0';
    bool ok = row != NULL && gen_limit_case(row, draws) && sema_limit_unit(number, unit, sizeof(unit));
    if (ok)
    {
        const int n0 = snprintf(src_dir, sizeof(src_dir), "%s/lim_src", work_dir);
        const int n1 = snprintf(out_dir, sizeof(out_dir), "%s/lim_out", work_dir);
        const int n2 = snprintf(target_c, sizeof(target_c), "%s/lim_src/target.c", work_dir);
        const int n3 = snprintf(ref_o, sizeof(ref_o), "%s/ref.o", work_dir);
        const int n4 = snprintf(ref_d, sizeof(ref_d), "%s/ref.d", work_dir);
        const int n5 = snprintf(target_o, sizeof(target_o), "%s/target.o", work_dir);
        const int n6 = snprintf(target_d, sizeof(target_d), "%s/target.d", work_dir);
        const int n7 = snprintf(log, sizeof(log), "%s/limit.txt", work_dir);
        const int n8 = snprintf(program, sizeof(program), "%s/limit.x", work_dir);
        ok = n0 > 0 && (size_t)n0 < sizeof(src_dir) &&
             n1 > 0 && (size_t)n1 < sizeof(out_dir) &&
             n2 > 0 && (size_t)n2 < sizeof(target_c) &&
             n3 > 0 && (size_t)n3 < sizeof(ref_o) &&
             n4 > 0 && (size_t)n4 < sizeof(ref_d) &&
             n5 > 0 && (size_t)n5 < sizeof(target_o) &&
             n6 > 0 && (size_t)n6 < sizeof(target_d) &&
             n7 > 0 && (size_t)n7 < sizeof(log) &&
             n8 > 0 && (size_t)n8 < sizeof(program);
        if (ok)
        {
            sema_remove_dir(src_dir, 2);
            ok = gen_batch_mkdir(work_dir) && gen_batch_mkdir(out_dir) &&
                 gen_limit_write_files(src_dir, row->entry, row->pos) &&
                 gen_batch_write_file(target_c, unit);
        }
        if (!ok)
        {
            snprintf(reason, cap, "cannot set up limit workspace");
        }
    }
    if (ok)
    {
        const GenLimitEntry* const e = &gen_limit_registry[row->entry];
        char fbuf[260][64];
        char* fargs[320];
        const uint32_t fn = gen_limit_flags_argv(row->entry, row->pos, "../lim_src", fbuf, fargs);
        char want[32];
        snprintf(want, sizeof(want), "%u", row->expected);
        (void)unlink(ref_o);
        (void)unlink(ref_d);
        (void)unlink(target_o);
        (void)unlink(target_d);
        const char* ref_argv[384];
        uint32_t rac = 0;
        ref_argv[rac++] = driver->linker;
        ref_argv[rac++] = "-std=gnu17";
        ref_argv[rac++] = "-O0";
        ref_argv[rac++] = "-fno-pie";
        ref_argv[rac++] = "-w";
        for (uint32_t i = 0; i < fn; i += 1)
        {
            ref_argv[rac++] = fargs[i];
        }
        ref_argv[rac++] = "-c";
        ref_argv[rac++] = "../lim_src/target.c";
        ref_argv[rac++] = "-o";
        ref_argv[rac++] = "../ref.o";
        ref_argv[rac] = NULL;
        const int ref_status = sema_spawn_in(out_dir, ref_argv, log, BUSTER_SEMA_TIMEOUT_SECONDS);
        if (ref_status != 0)
        {
            char line[256];
            (void)sema_batch_first_line(log, line, sizeof(line));
            snprintf(reason, cap, "reference clang failed (status 0x%x)%s%s", (unsigned)ref_status, line[0] != '\0' ? ": " : "", line);
            ok = false;
        }
        else
        {
            SemaText ref_got = { { 0 } };
            sema_run_program(driver, ref_o, NULL, program, log, &ref_got);
            if (strcmp(ref_got.bytes, want) != 0)
            {
                snprintf(reason, cap, "reference clang got %s, want %s", ref_got.bytes, want);
                ok = false;
            }
        }
        if (ok)
        {
            const char* drv_argv[BUSTER_SEMA_MAX_ARGUMENTS + 360];
            uint32_t dac = 0;
            drv_argv[dac++] = driver->path;
            for (uint32_t i = 0; i < driver->argument_count; i += 1)
            {
                drv_argv[dac++] = driver->arguments[i];
            }
            for (uint32_t i = 0; i < fn; i += 1)
            {
                drv_argv[dac++] = fargs[i];
            }
            drv_argv[dac++] = "-c";
            drv_argv[dac++] = "../lim_src/target.c";
            drv_argv[dac++] = "-o";
            drv_argv[dac++] = "../target.o";
            drv_argv[dac] = NULL;
            const int st = sema_spawn_in(out_dir, drv_argv, log, BUSTER_SEMA_TIMEOUT_SECONDS);
            if (row->pos < 2)
            {
                if (st != 0)
                {
                    char line[256];
                    (void)sema_batch_first_line(log, line, sizeof(line));
                    snprintf(reason, cap, "refused below/at limit %s (%u) (status 0x%x)%s%s", e->name, row->count, (unsigned)st, line[0] != '\0' ? ": " : "", line);
                    ok = false;
                }
                else if (!gen_batch_check_object(target_o, "object", reason, cap))
                {
                    ok = false;
                }
                else
                {
                    SemaText got = { { 0 } };
                    sema_run_program(driver, target_o, NULL, program, log, &got);
                    if (strcmp(got.bytes, want) != 0)
                    {
                        snprintf(reason, cap, "got %s, want %s", got.bytes, want);
                        ok = false;
                    }
                }
            }
            else
            {
                const bool exited = st >= 0 && WIFEXITED(st);
                const int code = exited ? WEXITSTATUS(st) : -1;
                const bool has_obj = access(target_o, F_OK) == 0;
                size_t lsize = 0;
                char* const ltext = (char*)sema_read(log, &lsize);
                if (st >= 0 && WIFSIGNALED(st))
                {
                    snprintf(reason, cap, "above limit %s (%u): signal %d", e->name, row->count, WTERMSIG(st));
                    ok = false;
                }
                else if (code == 0)
                {
                    snprintf(reason, cap, "accepted above limit %s (%u > %u)", e->name, row->count, e->at);
                    ok = false;
                }
                else if (!exited || code != 1)
                {
                    snprintf(reason, cap, "above limit %s (%u): exit status %d instead of 1", e->name, row->count, code);
                    ok = false;
                }
                else if (has_obj)
                {
                    snprintf(reason, cap, "above limit %s (%u): emitted object despite refusal", e->name, row->count);
                    ok = false;
                }
                else if (ltext == NULL || strstr(ltext, e->diag) == NULL)
                {
                    char line[160];
                    (void)sema_batch_first_line(log, line, sizeof(line));
                    snprintf(reason, cap, "above limit %s (%u): missing '%s', got '%s'", e->name, row->count, e->diag, line);
                    ok = false;
                }
                free(ltext);
            }
        }
    }
    free(row);
    return ok;
}

static int sema_limits_check(const SemaDriver* driver, const char* range_text, uint32_t jobs)
{
    static const char* const pos_names[GEN_LIMIT_POSITIONS] = { "below", "at", "above" };
    uint32_t first = 0;
    uint32_t last = 0;
    bool ok = sema_parse_range(range_text, &first, &last);
    if (!ok)
    {
        fprintf(stderr, "sema: bad case range `%s`\n", range_text);
    }
    const uint32_t count = ok ? last - first + 1 : 0;
    char dir[] = "/tmp/wf_sema.XXXXXX";
    const bool made = ok && mkdtemp(dir) != NULL;
    SemaText* const reasons = made ? mmap(NULL, (size_t)count * sizeof(SemaText), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0) : MAP_FAILED;
    ok = made && reasons != MAP_FAILED;
    const uint32_t workers = ok && jobs < count ? jobs : (ok ? count : 0);
    pid_t pids[BUSTER_SEMA_MAX_JOBS] = { 0 };
    uint32_t launched = 0;
    for (uint32_t j = 0; ok && j < workers; j += 1)
    {
        pids[j] = fork();
        if (pids[j] == 0)
        {
            char work[BUSTER_SEMA_PATH_BYTES];
            snprintf(work, sizeof(work), "%s/j%u", dir, j);
            for (uint32_t idx = j; idx < count; idx += workers)
            {
                char reason[BUSTER_SEMA_ANSWER_BYTES];
                if (!sema_limit_case_check(driver, work, first + idx, reason, sizeof(reason)))
                {
                    snprintf(reasons[idx].bytes, sizeof(reasons[idx].bytes), "%s", reason[0] != '\0' ? reason : "failed");
                }
            }
            _exit(0);
        }
        if (pids[j] > 0)
        {
            launched += 1;
        }
        else
        {
            ok = false;
        }
    }
    for (uint32_t j = 0; j < launched; j += 1)
    {
        int status = -1;
        ok = waitpid(pids[j], &status, 0) == pids[j] && status == 0 && ok;
    }
    uint32_t wrong = 0;
    if (ok)
    {
        for (uint32_t idx = 0; idx < count; idx += 1)
        {
            if (reasons[idx].bytes[0] != '\0')
            {
                wrong += 1;
                if (wrong <= BUSTER_SEMA_MAX_REPORTS)
                {
                    uint8_t draws[GEN_LIMIT_DRAWS] = { 0 };
                    (void)gen_limit_prefix(draws, first + idx);
                    const uint32_t entry = draws[GEN_LIMIT_ENTRY];
                    const uint32_t pos = draws[GEN_LIMIT_POS];
                    printf("sema limit-v1: case %u (%s, %s=%u): %s\n",
                           first + idx, gen_limit_registry[entry].name, pos_names[pos], gen_limit_count_for(entry, pos), reasons[idx].bytes);
                }
            }
        }
        printf("sema limit-v1: %u cases: %u right, %u wrong\n", count, count - wrong, wrong);
    }
    if (reasons != MAP_FAILED)
    {
        (void)munmap(reasons, (size_t)count * sizeof(SemaText));
    }
    if (made)
    {
        sema_remove_dir(dir, 4);
    }
    return ok && wrong == 0 ? 0 : 1;
}

static bool sema_faulty_takes_operand(const char* flag)
{
    return strcmp(flag, "-I") == 0 || strcmp(flag, "-iquote") == 0 || strcmp(flag, "-isystem") == 0 ||
           strcmp(flag, "-idirafter") == 0 || strcmp(flag, "-include") == 0 ||
           strcmp(flag, "-MT") == 0 || strcmp(flag, "-D") == 0 || strcmp(flag, "-U") == 0;
}

static int sema_faulty_limit_cc(int argc, char** argv)
{
    const char* const name = argv[2];
    const char* const clang = argv[3];
    const char* flags[384];
    uint32_t flag_count = 0;
    const char* in_path = NULL;
    const char* out_path = NULL;
    for (int i = 4; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "-c") != 0)
        {
            if (strcmp(a, "-o") == 0 && i + 1 < argc)
            {
                out_path = argv[i + 1];
                i += 1;
            }
            else if (sema_faulty_takes_operand(a) && i + 1 < argc && flag_count + 2 < BUSTER_SEMA_COUNT(flags))
            {
                flags[flag_count++] = argv[i];
                flags[flag_count++] = argv[i + 1];
                i += 1;
            }
            else if (a[0] == '-' && flag_count + 1 < BUSTER_SEMA_COUNT(flags))
            {
                flags[flag_count++] = argv[i];
            }
            else if (a[0] != '-' && in_path == NULL)
            {
                in_path = a;
            }
        }
    }
    int status = 2;
    char diag[256] = "";
    bool wrap_brace = false;
    if (in_path != NULL && out_path != NULL)
    {
        if (gen_limit_standin_check(name, argc - 4, argv + 4, in_path, diag, sizeof(diag), &wrap_brace))
        {
            fprintf(stderr, "%s:1:1: %s\n", in_path, diag);
            status = 1;
        }
        else
        {
            char tmp_path[BUSTER_SEMA_PATH_BYTES];
            const char* compile_in = in_path;
            bool ok = true;
            if (wrap_brace)
            {
                size_t bytes = 0;
                char* const text = (char*)sema_read(in_path, &bytes);
                const char* const hit = text != NULL ? strstr(text, "a += 1;") : NULL;
                const int tn = snprintf(tmp_path, sizeof(tmp_path), "%s.fault.c", out_path);
                FILE* const f = hit != NULL && tn > 0 && (size_t)tn < sizeof(tmp_path) ? fopen(tmp_path, "wb") : NULL;
                ok = f != NULL;
                if (ok)
                {
                    (void)fwrite(text, 1, (size_t)(hit - text), f);
                    fputs("a += 0;", f);
                    fputs(hit + 7, f);
                    ok = fclose(f) == 0;
                    compile_in = tmp_path;
                }
                free(text);
            }
            if (ok)
            {
                const char* cmd[400];
                uint32_t n = 0;
                cmd[n++] = clang;
                cmd[n++] = "-std=gnu17";
                cmd[n++] = "-w";
                for (uint32_t i = 0; i < flag_count; i += 1)
                {
                    cmd[n++] = flags[i];
                }
                cmd[n++] = "-c";
                cmd[n++] = compile_in;
                cmd[n++] = "-o";
                cmd[n++] = out_path;
                cmd[n] = NULL;
                status = sema_spawn(cmd, "/dev/null", BUSTER_SEMA_TIMEOUT_SECONDS);
            }
            else
            {
                status = 1;
            }
        }
    }
    return status == 0 ? 0 : 1;
}

static int sema_faulty_batch_cc(int argc, char** argv)
{
    const char* const name = argv[2];
    const char* const clang = argv[3];
    const char* flags[48];
    uint32_t flag_count = 0;
    const char* inputs[4] = { NULL };
    uint32_t in_count = 0;
    const char* out_path = NULL;
    bool has_drop_def = false;
    bool has_drop_undef = false;
    for (int i = 4; i < argc; i += 1)
    {
        const char* const a = argv[i];
        if (strcmp(a, "-c") != 0)
        {
            if (strcmp(a, "-o") == 0 && i + 1 < argc)
            {
                out_path = argv[i + 1];
                i += 1;
            }
            else if (sema_faulty_takes_operand(a) && i + 1 < argc && flag_count + 2 < BUSTER_SEMA_COUNT(flags))
            {
                flags[flag_count++] = argv[i];
                flags[flag_count++] = argv[i + 1];
                i += 1;
            }
            else if (a[0] == '-' && flag_count + 1 < BUSTER_SEMA_COUNT(flags))
            {
                has_drop_def = has_drop_def || strncmp(a, "-DBATCH_DROP=", 13) == 0;
                has_drop_undef = has_drop_undef || strcmp(a, "-UBATCH_DROP") == 0;
                flags[flag_count++] = argv[i];
            }
            else if (a[0] != '-' && in_count < BUSTER_SEMA_COUNT(inputs))
            {
                inputs[in_count++] = a;
            }
        }
    }
    int status = 2;
    if (in_count == 1)
    {
        if (strcmp(name, "batch-flag") == 0 && out_path != NULL)
        {
            if (has_drop_def)
            {
                (void)gen_batch_write_file(".wf_leaked_drop", "1\n");
            }
            else
            {
                (void)unlink(".wf_leaked_drop");
            }
        }
        const char* cmd[64];
        uint32_t n = 0;
        cmd[n++] = clang;
        cmd[n++] = "-w";
        for (uint32_t i = 0; i < flag_count; i += 1)
        {
            cmd[n++] = flags[i];
        }
        cmd[n++] = "-c";
        cmd[n++] = inputs[0];
        if (out_path != NULL)
        {
            cmd[n++] = "-o";
            cmd[n++] = out_path;
        }
        cmd[n] = NULL;
        status = sema_spawn(cmd, "/dev/null", BUSTER_SEMA_TIMEOUT_SECONDS);
    }
    else if (in_count == 2)
    {
        if (strcmp(name, "batch-last-only") == 0)
        {
            status = 0;
        }
        else
        {
            const char* pre_cmd[64];
            uint32_t pn = 0;
            pre_cmd[pn++] = clang;
            pre_cmd[pn++] = "-w";
            for (uint32_t i = 0; i < flag_count; i += 1)
            {
                pre_cmd[pn++] = flags[i];
            }
            pre_cmd[pn++] = "-c";
            pre_cmd[pn++] = inputs[0];
            pre_cmd[pn] = NULL;
            status = sema_spawn(pre_cmd, "/dev/null", BUSTER_SEMA_TIMEOUT_SECONDS);
        }
        if (status == 0)
        {
            size_t pre_len = 0;
            size_t tgt_len = 0;
            char* const pre_text = (char*)sema_read(inputs[0], &pre_len);
            char* const tgt_text = (char*)sema_read(inputs[1], &tgt_len);
            const size_t leak_cap = tgt_len + 1024;
            char* const leak_buf = malloc(leak_cap);
            const bool text_leaked = pre_text != NULL && tgt_text != NULL && leak_buf != NULL &&
                                     gen_batch_inject_leak(name, pre_text, tgt_text, leak_buf, leak_cap);
            const bool flag_leaked = strcmp(name, "batch-flag") == 0 && has_drop_undef && access(".wf_leaked_drop", F_OK) == 0;
            (void)unlink(".wf_leaked_drop");
            bool replaced = false;
            if (text_leaked)
            {
                replaced = gen_batch_write_file(inputs[1], leak_buf);
                status = replaced ? 0 : 1;
            }
            if (status == 0)
            {
                const char* tgt_cmd[64];
                uint32_t tn = 0;
                tgt_cmd[tn++] = clang;
                tgt_cmd[tn++] = "-w";
                for (uint32_t i = 0; i < flag_count; i += 1)
                {
                    tgt_cmd[tn++] = flags[i];
                }
                if (flag_leaked)
                {
                    tgt_cmd[tn++] = "-DBATCH_DROP=77";
                }
                tgt_cmd[tn++] = "-c";
                tgt_cmd[tn++] = inputs[1];
                tgt_cmd[tn] = NULL;
                status = sema_spawn(tgt_cmd, "/dev/null", BUSTER_SEMA_TIMEOUT_SECONDS);
            }
            if (replaced && tgt_text != NULL)
            {
                status = gen_batch_write_file(inputs[1], tgt_text) ? status : 1;
            }
            free(leak_buf);
            free(tgt_text);
            free(pre_text);
        }
    }
    return status == 0 ? 0 : 1;
}

static int sema_print_unit(int argc, char** argv)
{
    static char unit[BUSTER_SEMA_UNIT_BYTES];
    bool ok = false;
    if (argc == 2 && (strcmp(argv[0], "abi-v1") == 0 || strcmp(argv[0], "scope-v1") == 0 ||
                      strcmp(argv[0], "pp-v1") == 0 || strcmp(argv[0], "batch-v1") == 0 ||
                      strcmp(argv[0], "num-v1") == 0 || strcmp(argv[0], "limit-v1") == 0))
    {
        char* end = NULL;
        const unsigned long number = strtoul(argv[1], &end, 10);
        ok = argv[1][0] >= '0' && argv[1][0] <= '9' && *end == '\0' && number <= UINT32_MAX;
        ok = ok && (strcmp(argv[0], "abi-v1") == 0 ? sema_abi_unit((uint32_t)number, unit, sizeof(unit)) :
                    strcmp(argv[0], "scope-v1") == 0 ? sema_scope_unit((uint32_t)number, unit, sizeof(unit)) :
                    strcmp(argv[0], "pp-v1") == 0 ? sema_pp_unit((uint32_t)number, unit, sizeof(unit)) :
                    strcmp(argv[0], "batch-v1") == 0 ? sema_batch_unit((uint32_t)number, unit, sizeof(unit)) :
                    strcmp(argv[0], "num-v1") == 0 ? sema_num_unit((uint32_t)number, unit, sizeof(unit)) :
                                                     sema_limit_unit((uint32_t)number, unit, sizeof(unit)));
    }
    else if (argc >= 3)
    {
        SemaCell cell = { 0 };
        cell.matrix = sema_find_matrix(argv[0]);
        const SemaMatrix* const m = cell.matrix != UINT32_MAX ? &sema_matrices[cell.matrix] : NULL;
        cell.row = m != NULL ? sema_find_row(m, argv[1]) : UINT32_MAX;
        cell.place = m != NULL ? sema_find_place(m, argv[2]) : UINT32_MAX;
        cell.other = m != NULL && m->crossed ? (argc == 4 ? sema_find_row(m, argv[3]) : UINT32_MAX) : 0u;
        ok = cell.row != UINT32_MAX && cell.place != UINT32_MAX && cell.other != UINT32_MAX && sema_unit(cell, unit, sizeof(unit));
    }
    if (ok)
    {
        printf("%s", unit);
    }
    else
    {
        fprintf(stderr, "sema: no such cell\n");
    }
    return ok ? 0 : 1;
}

static bool sema_expect(bool condition, const char* what)
{
    if (!condition)
    {
        fprintf(stderr, "sema self-test: %s\n", what);
    }
    return condition;
}

// The checksums of passing a value and returning it can agree. Check the source of each cell too,
// including whether it reads the object itself or dereferences a pointer to it.
static bool sema_test_abi(void)
{
    char unit[BUSTER_SEMA_UNIT_BYTES];
    bool ok = true;
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (uint32_t n = 1; ok && n <= GEN_ABI_CASES; n += 1)
    {
        const char* const expression = (n - 1) / GEN_ABI_TYPES % 2 == 0 ? "#define E(s) g_##s\n" : "#define E(s) *p_##s\n";
        const char* const use = n <= 2 * GEN_ABI_TYPES ? "take_##d(E(s));" : "return E(s);";
        const char* const tag = gen_abi_types[(n - 1) % GEN_ABI_TYPES].tag;
        char selection[96];
        snprintf(selection, sizeof(selection), "#define TYPES(X) X(%s)\n#undef EACH\n#define EACH(X, from) X(from, %s)\n", tag, tag);
        ok = sema_abi_unit(n, unit, sizeof(unit)) && strstr(unit, expression) != NULL && strstr(unit, use) != NULL && strstr(unit, selection) != NULL;
        if (ok)
        {
            hash = gen_replay_digest(hash, unit);
        }
    }
    return sema_expect(ok && hash == UINT64_C(0x625bd3c8ddb89ae5) && !sema_abi_unit(1, unit, 16), "abi-v1 units at 3725e507f and bounded output");
}

// The answer to a unit from a program that stands for a driver.
static bool sema_answers(const char* path, const char* clang, const char* dir, const char* unit, bool runs, const char* right, const char* want)
{
    const SemaDriver driver = {
        .path = path,
        .linker = clang,
    };
    SemaText got = { { 0 } };
    sema_compile(&driver, dir, 0u, unit, runs, NULL, right, &got);
    const bool ok = sema_starts_with(got.bytes, want) && (want[0] == 'b' || strcmp(got.bytes, want) == 0);
    if (!ok)
    {
        fprintf(stderr, "sema self-test: got `%s` instead of `%s` from %s for:\n%s", got.bytes, want, path, unit);
    }
    return ok;
}

static bool sema_test_scopes(const char* clang, const char* dir)
{
    static const struct
    {
        uint32_t number;
        const char* trace;
    } checks[] = {
        { 1, "321" },
        { 2, "455" },
        { 15, "72741" },
        { 320, "89891" },
    };
    char unit[BUSTER_SEMA_UNIT_BYTES];
    bool ok = !sema_scope_unit(1, unit, 16);
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (uint32_t n = 1; ok && n <= GEN_SCOPE_CASES; n += 1)
    {
        ok = sema_scope_unit(n, unit, sizeof(unit));
        if (ok)
        {
            hash = gen_replay_digest(hash, unit);
        }
    }
    ok = ok && hash == UINT64_C(0x66b7bfd7ac6bc5ad);
    for (uint32_t i = 0; ok && i < BUSTER_SEMA_COUNT(checks); i += 1)
    {
        ok = sema_scope_unit(checks[i].number, unit, sizeof(unit)) && sema_answers(clang, clang, dir, unit, true, NULL, checks[i].trace);
    }
    return sema_expect(ok, "scope-v1 units at dc328c55f, binding traces and bounded unit");
}

static bool sema_replace_once(char* dst, size_t cap, const char* src, const char* find, const char* replace)
{
    const char* const hit = strstr(src, find);
    const size_t prefix = hit != NULL ? (size_t)(hit - src) : 0;
    const size_t rlen = strlen(replace);
    const size_t tail = hit != NULL ? strlen(hit + strlen(find)) : 0;
    const bool ok = hit != NULL && prefix + rlen + tail + 1 <= cap;
    if (ok)
    {
        memcpy(dst, src, prefix);
        memcpy(dst + prefix, replace, rlen);
        memcpy(dst + prefix + rlen, hit + strlen(find), tail + 1);
    }
    return ok;
}

static bool sema_test_pp(const char* clang, const char* dir)
{
    static const uint32_t cases[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 17, 22, 30, 145, 296, 576 };
    char unit[BUSTER_SEMA_UNIT_BYTES];
    char mutated[BUSTER_SEMA_UNIT_BYTES];
    char want[32];
    char wrong[32];
    bool ok = !sema_pp_unit(1, unit, 16);
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (uint32_t n = 1; ok && n <= GEN_PP_CASES; n += 1)
    {
        ok = sema_pp_unit(n, unit, sizeof(unit));
        if (ok)
        {
            hash = gen_replay_digest(hash, unit);
        }
    }
    ok = ok && hash == UINT64_C(0x22871b9d969a5535);
    for (uint32_t i = 0; ok && i < BUSTER_SEMA_COUNT(cases); i += 1)
    {
        uint8_t draws[GEN_PP_DRAWS] = { 0 };
        (void)gen_pp_prefix(draws, cases[i]);
        snprintf(want, sizeof(want), "%u", gen_pp_expected(draws[GEN_PP_RULE], 1));
        ok = sema_pp_unit(cases[i], unit, sizeof(unit)) && sema_answers(clang, clang, dir, unit, true, NULL, want);
    }
    if (ok)
    {
        // Planted expansion errors across rescanning, token pasting and stringification.
        ok = sema_pp_unit(1, unit, sizeof(unit)) && sema_replace_once(mutated, sizeof(mutated), unit, "PP_H(PP_H(", "PP_H((") &&
             sema_answers(clang, clang, dir, mutated, true, NULL, "5") && sema_outcome("9", "5") == BUSTER_SEMA_WRONG_VALUE;
        ok = ok && sema_pp_unit(4, unit, sizeof(unit)) && sema_replace_once(mutated, sizeof(mutated), unit, "PP_CAT(v_, PP_RAW)", "PP_CAT(v_, PP_EXP)") &&
             sema_answers(clang, clang, dir, mutated, true, NULL, "707") && sema_outcome("307", "707") == BUSTER_SEMA_WRONG_VALUE;
        snprintf(want, sizeof(want), "%u", gen_pp_expected(7, 1));
        snprintf(wrong, sizeof(wrong), "%u", gen_pp_hash("leftright|a b", 3));
        ok = ok && sema_pp_unit(8, unit, sizeof(unit)) && sema_replace_once(mutated, sizeof(mutated), unit, "/**/", "") &&
             sema_answers(clang, clang, dir, mutated, true, NULL, wrong) && sema_outcome(want, wrong) == BUSTER_SEMA_WRONG_VALUE;
    }
    return sema_expect(ok, "pp-v1 units at 6db27d655, expansion traces, planted errors and bounded unit");
}

static bool sema_test_batch(const char* self_path, const char* clang, const char* dir)
{
    static const struct
    {
        const char* name;
        uint32_t hit_case;
        uint32_t clean_case;
        bool obj_only;
    } leaks[] = {
        { "batch-macro", 1, 2, false },
        { "batch-hdr", 2, 1, false },
        { "batch-pack", 5, 1, false },
        { "batch-flag", 7, 1, false },
        { "batch-obj", 6, 1, true },
    };
    char unit[BUSTER_SEMA_UNIT_BYTES];
    char work[BUSTER_SEMA_PATH_BYTES];
    char reason[BUSTER_SEMA_ANSWER_BYTES];
    bool ok = !sema_batch_unit(1, unit, 16);
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    for (uint32_t n = 1; ok && n <= GEN_BATCH_CASES; n += 1)
    {
        ok = sema_batch_unit(n, unit, sizeof(unit)) &&
             strstr(unit, "_Static_assert") != NULL &&
             strstr(unit, "batch_cli_sig()") != NULL;
        if (ok)
        {
            hash = gen_replay_digest(hash, unit);
        }
    }
    ok = ok && hash == UINT64_C(0xe1c49415d9f88ba5);
    const int wn = snprintf(work, sizeof(work), "%s/batch_self", dir);
    ok = ok && wn > 0 && (size_t)wn < sizeof(work);
    const SemaDriver clean_driver = {
        .path = clang,
        .linker = clang,
    };
    for (uint32_t n = 1; ok && n <= GEN_BATCH_SCENARIOS * GEN_BATCH_FLAG_SETS; n += 1)
    {
        ok = sema_batch_case_check(&clean_driver, work, n, reason, sizeof(reason));
        if (!ok)
        {
            fprintf(stderr, "sema self-test: batch-v1 clean case %u failed: %s\n", n, reason);
        }
    }
    const SemaDriver noop_driver = {
        .path = self_path,
        .arguments = { "--fault-batch", "batch-noop", clang },
        .argument_count = 3,
        .linker = clang,
    };
    for (uint32_t n = 1; ok && n <= GEN_BATCH_SCENARIOS * GEN_BATCH_FLAG_SETS; n += 1)
    {
        ok = sema_batch_case_check(&noop_driver, work, n, reason, sizeof(reason));
        if (!ok)
        {
            fprintf(stderr, "sema self-test: batch-v1 noop control case %u failed: %s\n", n, reason);
        }
    }
    const SemaDriver last_only_driver = {
        .path = self_path,
        .arguments = { "--fault-batch", "batch-last-only", clang },
        .argument_count = 3,
        .linker = clang,
    };
    static const uint32_t last_only_cases[] = { 1, 19 };
    for (uint32_t i = 0; ok && i < BUSTER_SEMA_COUNT(last_only_cases); i += 1)
    {
        ok = !sema_batch_case_check(&last_only_driver, work, last_only_cases[i], reason, sizeof(reason)) &&
             strstr(reason, "missing or invalid predecessor object") != NULL;
        if (!ok)
        {
            fprintf(stderr, "sema self-test: batch-v1 last-only case %u failed (reason=%s)\n", last_only_cases[i], reason);
        }
    }
    for (uint32_t i = 0; ok && i < BUSTER_SEMA_COUNT(leaks); i += 1)
    {
        const SemaDriver leaky = {
            .path = self_path,
            .arguments = { "--fault-batch", leaks[i].name, clang },
            .argument_count = 3,
            .linker = clang,
        };
        const bool caught = !sema_batch_case_check(&leaky, work, leaks[i].hit_case, reason, sizeof(reason)) &&
                            strstr(reason, "batch object differs from alone") != NULL &&
                            (leaks[i].obj_only ? strstr(reason, "got ") == NULL : strstr(reason, "got ") != NULL);
        const bool clean = sema_batch_case_check(&leaky, work, leaks[i].clean_case, reason, sizeof(reason));
        ok = caught && clean;
        if (!ok)
        {
            fprintf(stderr, "sema self-test: batch-v1 planted leak %s failed (caught=%d clean=%d reason=%s)\n",
                    leaks[i].name, caught ? 1 : 0, clean ? 1 : 0, reason);
        }
    }
    if (wn > 0 && (size_t)wn < sizeof(work))
    {
        sema_remove_dir(work, 4);
    }
    return sema_expect(ok, "batch-v1 units at 7e222ee5a, object invariance, planted state leaks and bounded unit");
}

static bool sema_test_num(const char* clang, const char* dir)
{
    static const uint32_t checks[] = { 1, 10, 22, 43, 53, 98, 108, 112, 212, 224, 337, 449, 673, 896 };
    static const struct
    {
        uint32_t number;
        const char* find;
        const char* replace;
    } planted[] = {
        { 22, "static const T nc = (unsigned short)1;", "static const T nc = (unsigned short)33536;" },
        { 43, "-2147483647 - 1", "-2147483647" },
        { 10, "0x1.000001p0f", "0x1.000002p0f" },
        { 53, "1.00000000000000011102230246251565404236316680908203125;", "1.0000000000000002220446049250313080847263336181640625;" },
        { 212, "volatile long nb = 2147483647L; T nv = nb + 1L;", "volatile long nb = 2147483647L; T nv = nb;" },
    };
    char unit[BUSTER_SEMA_UNIT_BYTES];
    char mutated[BUSTER_SEMA_UNIT_BYTES];
    char want[32];
    bool ok = !sema_num_unit(1, unit, 16);
    for (uint32_t n = 1; ok && n <= GEN_NUM_CASES; n += 1)
    {
        ok = sema_num_unit(n, unit, sizeof(unit)) &&
             strstr(unit, "_Static_assert") != NULL &&
             strstr(unit, "nb_exp[") != NULL &&
             strstr(unit, "memcpy(nb_arr, &nr,") != NULL;
    }
    for (uint32_t i = 0; ok && i < BUSTER_SEMA_COUNT(checks); i += 1)
    {
        uint8_t draws[GEN_NUM_DRAWS] = { 0 };
        (void)gen_num_prefix(draws, checks[i]);
        snprintf(want, sizeof(want), "%u", gen_num_expected(draws[GEN_NUM_TYPE], draws[GEN_NUM_POINT], 1));
        ok = sema_num_unit(checks[i], unit, sizeof(unit)) && sema_answers(clang, clang, dir, unit, true, NULL, want);
    }
    const SemaDriver ref_driver = {
        .path = clang,
        .linker = clang,
    };
    for (uint32_t i = 0; ok && i < BUSTER_SEMA_COUNT(planted); i += 1)
    {
        uint8_t draws[GEN_NUM_DRAWS] = { 0 };
        (void)gen_num_prefix(draws, planted[i].number);
        snprintf(want, sizeof(want), "%u", gen_num_expected(draws[GEN_NUM_TYPE], draws[GEN_NUM_POINT], 1));
        SemaText got = { { 0 } };
        ok = sema_num_unit(planted[i].number, unit, sizeof(unit)) &&
             sema_replace_once(mutated, sizeof(mutated), unit, planted[i].find, planted[i].replace);
        if (ok)
        {
            sema_compile(&ref_driver, dir, 0, mutated, true, NULL, NULL, &got);
            ok = sema_outcome(want, got.bytes) == BUSTER_SEMA_WRONG_VALUE;
        }
    }
    return sema_expect(ok, "num-v1 byte-exact checks, hash-collision and off-by-one faults and bounded unit");
}

static bool sema_test_limits(const char* self_path, const char* clang, const char* dir)
{
    static const struct
    {
        const char* name;
        uint32_t hit_case;
        uint32_t clean_case;
        const char* want_msg;
    } planted[] = {
        { "limit-obo-tight", 36, 4, "refused below/at limit array-dims-row" },
        { "limit-obo-loose", 65, 33, "accepted above limit fn-params" },
        { "limit-obo-cli", 92, 60, "accepted above limit cli-inc-dirs" },
        { "limit-obo-diag", 76, 44, "missing 'preprocessor #if nesting depth exceeded'" },
        { "limit-obo-wrap", 42, 10, "got " },
    };
    char unit[BUSTER_SEMA_UNIT_BYTES];
    char work[BUSTER_SEMA_PATH_BYTES];
    char reason[BUSTER_SEMA_ANSWER_BYTES];
    bool ok = !sema_limit_unit(1, unit, 16);
    for (uint32_t n = 1; ok && n <= GEN_LIMIT_CASES; n += 1)
    {
        ok = sema_limit_unit(n, unit, sizeof(unit)) && strstr(unit, "lim_run(void)") != NULL;
    }
    const int wn = snprintf(work, sizeof(work), "%s/limits_self", dir);
    ok = ok && wn > 0 && (size_t)wn < sizeof(work);
    const SemaDriver sound_driver = {
        .path = self_path,
        .arguments = { "--fault-limit", "limit-sound", clang },
        .argument_count = 3,
        .linker = clang,
    };
    for (uint32_t n = 1; ok && n <= GEN_LIMIT_COUNT * GEN_LIMIT_POSITIONS; n += 1)
    {
        ok = sema_limit_case_check(&sound_driver, work, n, reason, sizeof(reason));
        if (!ok)
        {
            fprintf(stderr, "sema self-test: limit-v1 sound case %u failed: %s\n", n, reason);
        }
    }
    for (uint32_t i = 0; ok && i < BUSTER_SEMA_COUNT(planted); i += 1)
    {
        const SemaDriver faulty = {
            .path = self_path,
            .arguments = { "--fault-limit", planted[i].name, clang },
            .argument_count = 3,
            .linker = clang,
        };
        const bool caught = !sema_limit_case_check(&faulty, work, planted[i].hit_case, reason, sizeof(reason)) &&
                            strstr(reason, planted[i].want_msg) != NULL;
        const bool clean = sema_limit_case_check(&faulty, work, planted[i].clean_case, reason, sizeof(reason));
        ok = caught && clean;
        if (!ok)
        {
            fprintf(stderr, "sema self-test: limit-v1 planted %s failed (caught=%d clean=%d reason=%s)\n",
                    planted[i].name, caught ? 1 : 0, clean ? 1 : 0, reason);
        }
    }
    if (wn > 0 && (size_t)wn < sizeof(work))
    {
        sema_remove_dir(work, 4);
    }
    return sema_expect(ok, "limit-v1 registered limits, planted off-by-ones and bounded unit");
}

static bool sema_test_judge(void)
{
    bool ok = sema_expect(sema_outcome("1", "1") == BUSTER_SEMA_ACCEPTED_RIGHT, "equal answers must be right");
    ok = sema_expect(sema_outcome("refused", "refused") == BUSTER_SEMA_REFUSED_RIGHT, "a right refusal must count as one") && ok;
    ok = sema_expect(sema_outcome("1", "2") == BUSTER_SEMA_WRONG_VALUE, "another value must be a wrong value") && ok;
    ok = sema_expect(sema_outcome("refused", "1") == BUSTER_SEMA_MISSING_REFUSAL, "an accepted invalid unit must be a missing refusal") && ok;
    ok = sema_expect(sema_outcome("1", "refused") == BUSTER_SEMA_FALSE_REFUSAL, "a refused valid unit must be a false refusal") && ok;
    ok = sema_expect(sema_outcome("1", "ends: signal 11") == BUSTER_SEMA_ABNORMAL_END, "a crash of the program must be an abnormal end") && ok;
    ok = sema_expect(sema_outcome("1", "broken: x") == BUSTER_SEMA_BROKEN && sema_outcome("refused", "broken: x") == BUSTER_SEMA_BROKEN && sema_outcome("1", "") == BUSTER_SEMA_BROKEN, "a crash of the driver and a cell without an answer must be broken") && ok;
    ok = sema_expect(sema_verdict(BUSTER_SEMA_WRONG_VALUE, "2", "") == BUSTER_SEMA_NEW, "an unlisted wrong cell must fail") && ok;
    ok = sema_expect(sema_verdict(BUSTER_SEMA_WRONG_VALUE, "2", "2") == BUSTER_SEMA_KNOWN, "a listed one must be known") && ok;
    ok = sema_expect(sema_verdict(BUSTER_SEMA_WRONG_VALUE, "3", "2") == BUSTER_SEMA_CHANGED, "a listed one that is wrong in another way must fail") && ok;
    ok = sema_expect(sema_verdict(BUSTER_SEMA_ACCEPTED_RIGHT, "1", "2") == BUSTER_SEMA_FIXED, "a listed one that is right must fail") && ok;
    ok = sema_expect(sema_verdict(BUSTER_SEMA_BROKEN, "broken: x", "broken: x") == BUSTER_SEMA_NEW, "a broken cell must fail even when it is listed") && ok;
    ok = sema_expect(sema_usable("7") && sema_usable("refused"), "a value and a refusal must be frozen") && ok;
    ok = sema_expect(!sema_usable("ends: exit 3") && !sema_usable("broken: x") && !sema_usable("unsteady") && !sema_usable(""), "a crash, an unsteady answer and no answer must not be frozen") && ok;
    return ok;
}

static bool sema_test_files(void)
{
    SemaList list = sema_list_new();
    SemaPicks* const picks = calloc(1u, sizeof(*picks));
    char good[] = "// c\n#5\tT1\tdecl\tint @\t7\tfile\tstatic\n#6\tT4\tredecl\tint x;\tfile\t1\tlong x;\n";
    char twice[] = "#5\tT1\tdecl\tint @\t7\tfile\tfile\n";
    char no_place[] = "#5\tT1\tdecl\tint @\t7\tnowhere\n";
    char no_row[] = "#5\tT1\tdecl\tint @@\t7\tfile\n";
    char no_issue[] = "?\t?\tdecl\tint @\t7\tfile\n";
    char star[] = "#7\tT4\tredecl\tint x;\tfile\taccepted\t*\n";
    char idle_star[] = "#7\tT4\tredecl\tlong x;\tfile\taccepted\t*\n";
    char partial[128];
    snprintf(partial, sizeof(partial), "// tables %016llx\ndecl\tint @\t7\tfile\n", (unsigned long long)sema_digest());
    char stale[] = "// tables 0000000000000000\ndecl\tint @\t7\tfile\n";
    char pick[] = "clang\tdecl\tint @\t*\t-\tx\ngcc\tredecl\t*\tfile\tlong x;\ty\n";
    char no_side[] = "either\tdecl\tint @\t*\t-\tx\n";
    char no_reason[] = "clang\tdecl\tint @\t*\t-\n";
    const SemaCell decl = {
        .matrix = sema_find_matrix("decl"),
    };
    const SemaCell redecl = {
        .matrix = sema_find_matrix("redecl"),
        .other = sema_find_row(&sema_matrices[sema_find_matrix("redecl")], "long x;"),
    };
    SemaText out;
    SemaText* const right = calloc(sema_matrix_base(BUSTER_SEMA_MATRICES), sizeof(*right));
    bool ok = sema_expect(list.answer != NULL && list.issue != NULL && list.slice != NULL && picks != NULL && right != NULL, "memory");
    if (ok)
    {
        // Of the first row's cells in redecl, only this one has to be refused.
        snprintf(right[sema_cell_index(redecl)].bytes, sizeof(right->bytes), "refused");
        fprintf(stderr, "sema self-test: ten messages about planted files follow\n");
        ok = sema_expect(sema_load(good, "good", right, &list), "a good list must load") && ok;
        ok = sema_expect(strcmp(list.answer[sema_cell_index(redecl)].bytes, "1") == 0 && strcmp(list.issue[sema_cell_index(decl)].bytes, "#5") == 0, "a list's lines must reach their cells") && ok;
        ok = sema_expect(!sema_load(twice, "planted", right, &list), "a cell with two lines must fail") && ok;
        ok = sema_expect(!sema_load(no_place, "planted", right, &list), "an unknown place must fail") && ok;
        ok = sema_expect(!sema_load(no_row, "planted", right, &list), "an unknown row must fail") && ok;
        ok = sema_expect(!sema_load(no_issue, "planted", right, &list), "a line without an issue must fail") && ok;
        SemaList over = sema_list_new();
        ok = sema_expect(sema_load(star, "good", right, &over), "a list with a `*` must load") && ok;
        ok = sema_expect(strcmp(over.answer[sema_cell_index(redecl)].bytes, "accepted") == 0 && over.answer[sema_cell_index(redecl) + 1u].bytes[0] == '\0', "a list's `*` must reach the cells that have to be refused, and no other") && ok;
        ok = sema_expect(!sema_load(idle_star, "planted", right, &over), "a `*` for no cell must fail") && ok;
        ok = sema_expect(sema_overlay("good", &over, &list) && strcmp(list.answer[sema_cell_index(redecl)].bytes, "accepted") == 0, "a second list must win") && ok;
        sema_store(&over, sema_cell_index(redecl), "right", "#7", "O1");
        ok = sema_expect(sema_overlay("good", &over, &list) && list.answer[sema_cell_index(redecl)].bytes[0] == '\0', "`right` must take a cell out") && ok;
        ok = sema_expect(!sema_overlay("planted", &over, &list), "`right` for a cell that isn't listed must fail") && ok;
        sema_list_free(&over);
    }
    sema_list_free(&list);
    list = sema_list_new();
    if (ok)
    {
        ok = sema_expect(!sema_load(partial, "planted", NULL, &list), "a cell without an answer must fail") && ok;
        sema_list_free(&list);
        list = sema_list_new();
        ok = sema_expect(!sema_load(stale, "planted", NULL, &list), "answers from other tables must fail") && ok;
        ok = sema_expect(!sema_load_picks(no_side, "planted", picks) && !sema_load_picks(no_reason, "planted", picks), "a pick needs a compiler and a reason") && ok;
        ok = sema_expect(sema_load_picks(pick, "good", picks), "good picks must load") && ok;
        ok = sema_expect(sema_pick(picks, decl, "1 || 2", &out) && strcmp(out.bytes, "1") == 0, "a pick of clang must take its answer") && ok;
        ok = sema_expect(sema_pick(picks, redecl, "1 || 2", &out) && strcmp(out.bytes, "2") == 0, "a pick of gcc must take its answer") && ok;
        ok = sema_expect(!sema_pick(picks, (SemaCell){ .matrix = redecl.matrix }, "1 || 2", &out), "a difference without a pick must fail") && ok;
        ok = sema_expect(sema_pick(picks, (SemaCell){ .matrix = redecl.matrix }, "3", &out) && strcmp(out.bytes, "3") == 0, "one answer needs no pick") && ok;
    }
    sema_list_free(&list);
    free(right);
    free(picks);
    return ok;
}

static void sema_do_nothing(int signal)
{
    (void)signal;
}

// The time limit, with a pidfd and without, and while signals keep interrupting the wait: a process that hangs is ended after
// its time, also one that ignores SIGALRM, and one that takes a while is left alone.
static bool sema_test_wait(void)
{
    static const char* const hangs[] = {
        "sleep",
        "60",
        NULL,
    };
    static const char* const ignores[] = {
        "sh",
        "-c",
        "trap '' ALRM; exec sleep 60",
        NULL,
    };
    static const char* const slow[] = {
        "sh",
        "-c",
        "sleep 0.1; exit 7",
        NULL,
    };
    const struct sigaction act = {
        .sa_handler = sema_do_nothing,
    };
    const struct itimerval often = {
        .it_interval = { .tv_usec = 20000 },
        .it_value = { .tv_usec = 20000 },
    };
    const struct itimerval never = { 0 };
    struct sigaction before;
    bool ok = sigaction(SIGALRM, &act, &before) == 0;
    for (uint32_t i = 0u; i < 4u; i += 1u)
    {
        const bool pidfd = (i & 1u) == 0u;
        ok = setitimer(ITIMER_REAL, i >= 2u ? &often : &never, NULL) == 0 && ok;
        const int64_t start = sema_milliseconds();
        const int hung = sema_spawn_by(hangs, "/dev/null", 200u, pidfd);
        const int64_t took = sema_milliseconds() - start;
        const int done = sema_spawn_by(slow, "/dev/null", 5000u, pidfd);
        ok = sema_expect(hung > 0 && WIFSIGNALED(hung) && WTERMSIG(hung) == SIGALRM && took >= 200 && took < 2000, "a process that hangs must be ended after its time") && ok;
        ok = sema_expect(done > 0 && WIFEXITED(done) && WEXITSTATUS(done) == 7, "a process within its time must end by itself") && ok;
    }
    (void)setitimer(ITIMER_REAL, &never, NULL);
    (void)sigaction(SIGALRM, &before, NULL);
    const int stubborn = sema_spawn_by(ignores, "/dev/null", 200u, true);
    ok = sema_expect(stubborn > 0 && WIFSIGNALED(stubborn) && WTERMSIG(stubborn) == SIGKILL, "a process that ignores SIGALRM must be killed") && ok;
    ok = sema_expect(sema_spawn_by(hangs, "/no/such/directory/log", 200u, true) != 0, "a process without its log must not count as run") && ok;
    return ok;
}

// Each planted fault has to be found as what it is, and a driver that does nothing must not read as one that refuses.
static int sema_self_test(const char* self_path, const char* clang)
{
    char dir[] = "/tmp/wf_sema.XXXXXX";
    bool ok = sema_expect(mkdtemp(dir) != NULL, "a scratch directory");
    ok = sema_test_abi() && ok;
    ok = ok && sema_test_scopes(clang, dir);
    ok = ok && sema_test_pp(clang, dir);
    ok = ok && sema_test_batch(self_path, clang, dir);
    ok = ok && sema_test_num(clang, dir);
    ok = ok && sema_test_limits(self_path, clang, dir);
    ok = sema_test_judge() && ok;
    ok = sema_test_files() && ok;
    ok = sema_test_wait() && ok;
    ok = sema_answers("true", clang, dir, "int s = 1;\n", false, NULL, "broken") && ok;
    ok = sema_answers("false", clang, dir, "int s = 1;\n", false, NULL, "broken") && ok;
    ok = sema_answers(clang, clang, dir, "int s = -2;\n", false, NULL, "-2") && ok;
    ok = sema_answers(clang, clang, dir, "int s = nope;\n", false, NULL, "refused") && ok;
    ok = sema_answers(clang, clang, dir, "int t = 1;\n", false, NULL, "broken: no symbol s") && ok;
    ok = sema_answers(clang, clang, dir, "int s = 7;\n", false, "refused", "accepted") && ok;
    ok = sema_answers("true", clang, dir, "int s = 7;\n", false, "refused", "broken") && ok;
    ok = sema_answers(clang, clang, dir, "int f(void) { static int s = 3; return s; }\n", false, NULL, "3") && ok;
    ok = sema_answers(clang, clang, dir, "int t[3]; int *s = t + 2;\n", false, NULL, "{ &t+8 }") && ok;
    ok = sema_answers(clang, clang, dir, "const char *s = \"abc\" + 1;\n", false, NULL, "{ &\"bc\" }") && ok;
    ok = sema_answers(clang, clang, dir, "int *s = (int[]){ 5, 6 };\n", false, NULL, "{ &<05000000> }") && ok;
    ok = sema_answers(clang, clang, dir, "struct { long c; int *p; } s = { 1, 0 };\n", false, NULL, "{ 0100000000000000 0000000000000000 }") && ok;
    // Equal values in objects of other sizes are other answers, also for a static without a symbol of its name.
    ok = sema_answers(clang, clang, dir, "int s = 5;\n", false, NULL, "5") && ok;
    ok = sema_answers(clang, clang, dir, "signed char s = 5;\n", false, NULL, "5 (1 byte)") && ok;
    ok = sema_answers(clang, clang, dir, "short s = 5;\n", false, NULL, "5 (2 bytes)") && ok;
    ok = sema_answers(clang, clang, dir, "long s = 5;\n", false, NULL, "5 (8 bytes)") && ok;
    ok = sema_answers(clang, clang, dir, "void *f(void) { static short t = 5; return &t; }\n", false, NULL, "5 (2 bytes)") && ok;
    ok = sema_answers(clang, clang, dir, "void *f(void) { static long t; return &t; }\n", false, NULL, "0 (8 bytes)") && ok;
    ok = sema_answers(clang, clang, dir, "void *f(void) { static char t; return &t; }\n", false, NULL, "0 (1 byte)") && ok;
    // An address needs eight bytes, wherever it starts.
    ok = sema_answers(clang, clang, dir, "int x; struct __attribute__((packed)) { char c; int *p; char d; } s = { 1, &x, 2 };\n", false, NULL, "{ 01 &x 02 }") && ok;
    ok = sema_answers(clang, clang, dir, "int x; __asm__(\".data\\n.globl s\\n.type s, @object\\n.size s, 4\\ns: .quad x\\n\");\n", false, NULL, "{ &x past the end }") && ok;
    ok = sema_answers(clang, clang, dir, "int printf(const char *, ...);\nint main(void) { printf(\"7\\n\"); return 0; }\n", true, NULL, "7") && ok;
    ok = sema_answers(clang, clang, dir, "int printf(const char *, ...);\nint main(void) { printf(\"7\\n\"); return 3; }\n", true, NULL, "ends: exit 3") && ok;
    ok = sema_answers(clang, clang, dir, "int printf(const char *, ...);\nint main(void) { printf(\"7\"); return 0; }\n", true, NULL, "ends: incomplete output") && ok;
    ok = sema_answers(clang, clang, dir, "int main(void) { __builtin_trap(); }\n", true, NULL, "ends: signal 4") && ok;
    ok = sema_answers(clang, clang, dir, "int main(void) { __builtin_trap(); }\n", true, "7", "ends: signal 4") && ok;
    ok = sema_answers(clang, clang, dir, "int printf(const char *, ...);\nint main(void) { int a; printf(\"%p\\n\", (void *)&a); return 0; }\n", true, "7", "unsteady") && ok;
    // Right the first time and wrong the second: judged against the right answer, and as a reference that has none yet.
    const char* const changes = "int printf(const char *, ...);\nchar *getenv(const char *);\nint main(void) { printf(\"%d\\n\", getenv(\"WF_SEMA\") == 0 ? 7 : 8); return 0; }\n";
    ok = sema_answers(clang, clang, dir, changes, true, "7", "unsteady") && ok;
    ok = sema_answers(clang, clang, dir, changes, true, NULL, "unsteady") && ok;
    ok = sema_answers(clang, clang, dir, "int nowhere(void);\nint main(void) { return nowhere(); }\n", true, NULL, "broken: does not link") && ok;
    sema_remove_files(dir, 0u);
    (void)rmdir(dir);
    printf("sema self-test: %s\n", ok ? "passed" : "FAILED");
    return ok ? 0 : 1;
}

int main(int argc, char** argv)
{
    int result = 2;
    if (argc >= 4 && strcmp(argv[1], "--fault-batch") == 0)
    {
        result = sema_faulty_batch_cc(argc, argv);
    }
    else if (argc >= 4 && strcmp(argv[1], "--fault-limit") == 0)
    {
        result = sema_faulty_limit_cc(argc, argv);
    }
    else
    {
        cpu_set_t cpus;
        CPU_ZERO(&cpus);
        long jobs = sched_getaffinity(0, sizeof(cpus), &cpus) == 0 ? CPU_COUNT(&cpus) : 1;
        SemaDriver driver = {
            .path = argc >= 3 ? argv[2] : "",
        };
        int count = argc;
        for (int i = 1; i < argc && count == argc; i += 1)
        {
            count = strcmp(argv[i], "--") == 0 ? i : count;
        }
        for (int i = count + 1; i < argc && driver.argument_count < BUSTER_SEMA_MAX_ARGUMENTS; i += 1)
        {
            driver.arguments[driver.argument_count++] = argv[i];
        }
        if (count >= 4 && strcmp(argv[count - 2], "--jobs") == 0)
        {
            jobs = strtol(argv[count - 1], NULL, 10);
            count -= 2;
        }
        jobs = jobs < 1 ? 1 : (jobs > (long)BUSTER_SEMA_MAX_JOBS ? (long)BUSTER_SEMA_MAX_JOBS : jobs);
        // The children inherit unwritten output.
        (void)setvbuf(stdout, NULL, _IOLBF, 0u);
        if (count == 7 && strcmp(argv[1], "--check") == 0)
        {
            driver.linker = argv[6];
            driver.expected = argv[3];
            result = sema_check(&driver, argv[3], argv[4], argv[5], (uint32_t)jobs, false);
        }
        else if (count == 7 && strcmp(argv[1], "--list") == 0)
        {
            driver.linker = argv[6];
            driver.expected = argv[3];
            result = sema_check(&driver, argv[3], argv[4], strcmp(argv[5], "-") != 0 ? argv[5] : NULL, (uint32_t)jobs, true);
        }
        else if (count == 6 && strcmp(argv[1], "--refresh") == 0)
        {
            result = sema_refresh(argv[2], argv[3], argv[4], argv[5], (uint32_t)jobs);
        }
        else if (count == 5 && strcmp(argv[1], "--batch") == 0)
        {
            driver.linker = argv[3];
            result = sema_batch_check(&driver, argv[4], (uint32_t)jobs);
        }
        else if (count == 5 && strcmp(argv[1], "--limits") == 0)
        {
            driver.linker = argv[3];
            result = sema_limits_check(&driver, argv[4], (uint32_t)jobs);
        }
        else if (count >= 4 && count <= 6 && strcmp(argv[1], "--unit") == 0)
        {
            result = sema_print_unit(count - 2, argv + 2);
        }
        else if (count == 3 && strcmp(argv[1], "--self-test") == 0)
        {
            result = sema_self_test(argv[0], argv[2]);
        }
        else
        {
            fprintf(stderr, "usage: wf_sema --check DRIVER EXPECTED PICKS KNOWN CLANG | --list DRIVER EXPECTED PICKS KNOWN|- CLANG | --refresh CLANG GCC EXPECTED PICKS | --batch DRIVER CLANG A..B | --limits DRIVER CLANG A..B | --unit MATRIX ROW PLACE [OTHER_ROW] | --unit abi-v1|scope-v1|pp-v1|batch-v1|num-v1|limit-v1 NUMBER | --self-test CLANG  [--jobs N] [-- DRIVER_ARGUMENT...]\n");
        }
    }
    return result;
}
