// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Standalone translation unit for the fused AVX-512 direct-to-ELF64 C17 compiler (#2850).
// Owns c_direct_lex.c, c_direct_x86.c, c_direct_types.c, and c_direct_cc.c privately so
// edits rebuild only this unit and internal symbols remain strictly TU-local.

#define _GNU_SOURCE

#include "buster/compiler/c_direct.h"
#include "buster/compiler/c_direct_cc.c"

#include <dirent.h>
#include <errno.h>
#include <sys/resource.h>
#include <limits.h>
#include <sys/wait.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>

// A unit is small unless its main file is this long (#3592). A small unit's arenas take base pages and its identifier
// tables start small. The arenas' 55 tables each start in a region of their own, and under transparent huge pages a
// unit that writes the first page of each has the kernel clear 2 MB for most of them: on the 9700X a one-function unit
// took 0.85 ms, 4.08 M of its 4.67 M cycles the kernel's, and 0.31 ms with base pages. For sqlite3.c's 9.5 MB huge
// pages are worth 2% (17.68 against 17.98 ms): the two meet at a few megabytes of source, most of which a main file
// below this has to get from its headers.
#define BUSTER_FDIRECT_LARGE_UNIT_BYTES (UINT64_C(1) << 20)

static bool c_direct_default_output_path(const char* input_path, char* buffer, size_t capacity)
{
    bool ok = false;
    if (input_path != NULL && input_path[0] != '\0')
    {
        const char* base = strrchr(input_path, '/');
        base = base != NULL ? base + 1 : input_path;
        const char* dot = strrchr(base, '.');
        const size_t stem_len = dot != NULL && dot > base ? (size_t)(dot - base) : strlen(base);
        if (stem_len > 0 && stem_len + 3u <= capacity)
        {
            memcpy(buffer, base, stem_len);
            buffer[stem_len] = '.';
            buffer[stem_len + 1u] = 'o';
            buffer[stem_len + 2u] = '\0';
            ok = true;
        }
    }
    return ok;
}

static bool c_direct_run_cmdline_macros(FastPP* pp, FastArena* scratch, const char* const* macros, uint32_t macro_count)
{
    bool ok = true;
    if (macro_count > 0)
    {
        uint64_t total_len = 0;
        for (uint32_t i = 0; i < macro_count; i += 1)
        {
            const char* m = macros[i];
            if (m != NULL && m[0] != '\0')
            {
                total_len += strlen(m) + 16u;
            }
        }
        char* buf = (char*)fast_arena_alloc(scratch, total_len + 16u, 16);
        if (buf == NULL)
        {
            ok = false;
        }
        else
        {
            uint64_t pos = 0;
            for (uint32_t i = 0; i < macro_count; i += 1)
            {
                const char* m = macros[i];
                if (m == NULL || m[0] == '\0') { continue; }
                const char kind = m[0];
                const char* body = m + 1;
                if (kind == 'D')
                {
                    const char* eq = strchr(body, '=');
                    memcpy(buf + pos, "#define ", 8);
                    pos += 8;
                    if (eq != NULL)
                    {
                        const size_t nlen = (size_t)(eq - body);
                        const size_t vlen = strlen(eq + 1);
                        memcpy(buf + pos, body, nlen);
                        pos += nlen;
                        buf[pos++] = ' ';
                        memcpy(buf + pos, eq + 1, vlen);
                        pos += vlen;
                    }
                    else
                    {
                        const size_t nlen = strlen(body);
                        memcpy(buf + pos, body, nlen);
                        pos += nlen;
                        buf[pos++] = ' ';
                        buf[pos++] = '1';
                    }
                    buf[pos++] = '\n';
                }
                else if (kind == 'U')
                {
                    const size_t nlen = strlen(body);
                    memcpy(buf + pos, "#undef ", 7);
                    pos += 7;
                    memcpy(buf + pos, body, nlen);
                    pos += nlen;
                    buf[pos++] = '\n';
                }
            }
            buf[pos] = '\0';
            if (pos > 0)
            {
                ok = fast_pp_run_buffer(pp, "<command line>", buf, pos);
            }
        }
    }
    return ok;
}

// A test's (c_direct_test_own_sink_objects): the unit's sink has buffers of its own, as a lane's among several has,
// so that the join copies and moves every fragment where an attached sink's are in place.
static bool c_direct_test_own_sink;

int c_direct_try_compile(const CDirectRequest* request)
{
    int status = 1; // 1 = clean bailout (caller runs full pipeline)
    if (request == NULL || request->input_path == NULL)
    {
        return 1;
    }

    char default_out[1024];
    const char* out_path = request->output_path;
    if (out_path == NULL)
    {
        if (!c_direct_default_output_path(request->input_path, default_out, sizeof(default_out)))
        {
            return 1;
        }
        out_path = default_out;
    }

    const int main_fd = open(request->input_path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (main_fd < 0) { return 1; }
    struct stat main_stat;
    if (fstat(main_fd, &main_stat) != 0 || !S_ISREG(main_stat.st_mode))
    {
        (void)close(main_fd);
        return 1;
    }
    const bool small = (uint64_t)main_stat.st_size < BUSTER_FDIRECT_LARGE_UNIT_BYTES;
    FastArena arena = { 0 };
    FastArena scratch = { 0 };
    if (!fast_arena_init(&arena, UINT64_C(32) * 1024u * 1024u, request->avoid_huge_pages || small) ||
        !fast_arena_init(&scratch, UINT64_C(6) * 1024u * 1024u, request->avoid_huge_pages || small))
    {
        fast_arena_destroy(&scratch);
        fast_arena_destroy(&arena);
        (void)close(main_fd);
        return 1;
    }

    FastPP* pp = (FastPP*)fast_arena_alloc(&scratch, sizeof(FastPP), 64);
    FastObj* obj = (FastObj*)fast_arena_alloc(&scratch, sizeof(FastObj), 64);
    FastImage* image = (FastImage*)fast_arena_alloc(&scratch, sizeof(FastImage), 64);
    FastCCState* cc = (FastCCState*)fast_arena_alloc(&scratch, sizeof(FastCCState), 64);

    bool ok = pp != NULL && obj != NULL && image != NULL && cc != NULL && fast_pp_init(pp, &arena, &scratch, small) &&
              (request->dependencies == NULL || fast_pp_collect_dependencies(pp));
    if (ok)
    {
        pp->unsigned_char = request->unsigned_char;
        fast_pp_set_language(pp, request->c23, request->strict_iso, request->no_gnu_keywords, request->trigraphs, request->raw_strings);
        pp->feature_query = request->feature_query;
        pp->feature_context = request->feature_context;
        // __BASE_FILE__ is the main file's in a forced include too.
        pp->base_file = request->input_path;
        for (uint32_t i = 0; i < request->directory_count; i += 1)
        {
            fast_pp_add_dir(pp, request->directories[i], request->directory_system != NULL && request->directory_system[i] != 0);
        }
        pp->angled_first = request->angled_first <= pp->dir_count ? request->angled_first : pp->dir_count;
    }

    if (request->mark_stage != NULL)
    {
        request->mark_stage(request->clock_context, request->stage_setup);
    }

    // 1. Predefines (their __STDC macros are builtins, #3577; a macro's text stays readable to the end), then
    // __FLT_EVAL_METHOD__, the full pipeline's builtin after either: a --predefines file doesn't define it (clang's -dM
    // leaves it out), where `#ifdef __FLT_EVAL_METHOD__` took the other branch and its #undef was quiet (#3577).
    if (ok)
    {
        pp->in_predefines = true;
        if (request->predefines_path != NULL)
        {
            // A system header's, as the full pipeline reads it (pp_run_prelude_macros).
            ok = fast_pp_run_file(pp, request->predefines_path, false, true, -1, NULL);
        }
        else if (request->predefines_text != NULL && request->predefines_length > 0)
        {
            ok = fast_pp_run_buffer(pp, "<predefines>", request->predefines_text, request->predefines_length);
        }
        char* eval_buf = ok ? (char*)fast_arena_alloc(&arena, 64u, 16) : NULL;
        if (eval_buf != NULL)
        {
            const int elen = snprintf(eval_buf, 64u, "#define __FLT_EVAL_METHOD__ %u\n", request->flt_eval_method);
            if (elen > 0)
            {
                ok = fast_pp_run_buffer(pp, "<predefines>", eval_buf, (uint64_t)elen);
            }
        }
        else
        {
            ok = false;
        }
        pp->in_predefines = false;
    }

    // 2. Command-line -D / -U macros
    if (ok)
    {
        ok = c_direct_run_cmdline_macros(pp, &scratch, request->macros, request->macro_count);
    }

    // 3. Forced -include files
    for (uint32_t i = 0; ok && i < request->include_count; i += 1)
    {
        const char* inc = request->includes[i];
        if (inc != NULL && inc[0] != '\0')
        {
            char resolved[1024];
            uint32_t dir_idx = 0;
            bool is_sys = false;
            if (access(inc, R_OK) == 0)
            {
                ok = fast_pp_run_file(pp, inc, false, false, -1, NULL);
            }
            else if (fast_pp_resolve_include(pp, inc, (uint32_t)strlen(inc), false, false, resolved, sizeof(resolved), &dir_idx, &is_sys, NULL))
            {
                ok = fast_pp_run_file(pp, resolved, false, is_sys, -1, NULL);
            }
            else
            {
                ok = false;
            }
        }
    }

    // 4. Main translation unit lex + preprocess
    if (ok)
    {
        ok = fast_pp_run_file(pp, request->input_path, true, false, main_fd, &main_stat);
    }
    else
    {
        (void)close(main_fd);
    }

    if (ok && request->out_token_count != NULL)
    {
        *request->out_token_count = pp->out_count;
    }

    if (ok && request->mark_stage != NULL)
    {
        request->mark_stage(request->clock_context, request->stage_preprocess);
    }

    // 5. Fused parse + typecheck + direct x86-64 machine-code generation
    if (ok)
    {
        // One lane: its sink is attached to the image, whose sections it writes in place (c_direct_x86.c).
        ok = fast_image_init(image, &arena, request->pic, request->unwind_tables) &&
             fast_obj_init(obj, &arena, request->pic, c_direct_test_own_sink ? NULL : image) &&
             fast_cc_init_state(cc, &arena, &scratch, pp, obj, image, request->unsigned_char, request->quiet) &&
             fast_cc_compile_unit(cc);
    }

    if (ok && request->mark_stage != NULL)
    {
        request->mark_stage(request->clock_context, request->stage_codegen);
    }

    // -MD and its kin (#3592): the files the unit read, of which the driver makes its rule now, so that a unit whose rule
    // it can't make leaves before an object is written. The main file is read but not listed (pp_dependencies).
    if (ok && request->dependencies != NULL)
    {
        if (pp->dependency_main != 0)
        {
            pp->dependency_records[pp->dependency_main - 1u].used = false;
        }
        ok = request->dependencies(request->dependency_context, pp->dependency_records, pp->dependency_count);
    }

    // 6. Direct single-writev ELF64 .o emission
    if (ok)
    {
        const bool wrote = fast_image_write_elf(image, out_path);
        if (request->mark_stage != NULL)
        {
            request->mark_stage(request->clock_context, request->stage_object_write);
        }
        if (wrote)
        {
            status = 0;
        }
        else
        {
            fprintf(stderr, "error: could not write object file %s\n", out_path);
            status = -1;
        }
    }

    // The rule that refused, for a caller that asks (#3577): the first bail's reason, the compiler's or else the
    // preprocessor's; a step that failed without one (a file that can't be read) is the setup's or the input's.
    if (status == 1 && request->out_bail_reason != NULL)
    {
        const char* reason = "setup or input";
        if (cc != NULL && cc->bailout && cc->bailout_reason != NULL)
        {
            reason = cc->bailout_reason;
        }
        else if (pp != NULL && pp->bailout && pp->bailout_reason != NULL)
        {
            reason = pp->bailout_reason;
        }
        *request->out_bail_reason = reason;
    }
    // Always release on bailout (caller will run full pipeline) or when caller requests cleanup
    if (status != 0 || request->release)
    {
        if (pp != NULL)
        {
            fast_pp_release_files(pp);
        }
        fast_arena_destroy(&scratch);
        fast_arena_destroy(&arena);
    }
    return status;
}

// ---------------------------------------------------------------------------------------------------------------------
// Self-tests for `build/compiler test-direct`

typedef struct CDirectExpectedSymbol CDirectExpectedSymbol;
struct CDirectExpectedSymbol
{
    const char* name;
    const void* bytes; // data to compare, or NULL for functions in increasing text-offset order
    uint32_t size;     // with no bytes, UINT32_MAX for a symbol the object must not have
};

static bool c_direct_test_symbols(const uint8_t* file, size_t size, const Elf64_Shdr* tables, uint32_t sections,
                                  const Elf64_Shdr* symtab, const CDirectExpectedSymbol* expected)
{
    bool ok = symtab->sh_link < sections;
    const Elf64_Shdr* names = ok ? tables + symtab->sh_link : NULL;
    ok = ok && names->sh_offset <= size && names->sh_size <= size - names->sh_offset;
    const Elf64_Sym* syms = (const Elf64_Sym*)(file + symtab->sh_offset);
    uint64_t next_text = 0;
    for (const CDirectExpectedSymbol* want = expected; ok && want->name != NULL; want += 1)
    {
        const size_t name_size = strlen(want->name) + 1u;
        const bool absent = want->bytes == NULL && want->size == UINT32_MAX;
        bool found = absent;
        for (size_t i = 0; i < symtab->sh_size / sizeof(*syms); i += 1)
        {
            const Elf64_Sym sym = syms[i];
            if (sym.st_name > names->sh_size || name_size > names->sh_size - sym.st_name ||
                memcmp(file + names->sh_offset + sym.st_name, want->name, name_size) != 0) { continue; }
            if (absent || sym.st_shndx == SHN_UNDEF || sym.st_shndx >= sections) { found = false; break; }
            const Elf64_Shdr* sec = tables + sym.st_shndx;
            if (sec->sh_offset > size || sec->sh_size > size - sec->sh_offset ||
                sym.st_value > sec->sh_size || sym.st_size > sec->sh_size - sym.st_value) { break; }
            if (want->bytes != NULL)
            {
                found = sym.st_size == want->size && memcmp(file + sec->sh_offset + sym.st_value, want->bytes, want->size) == 0;
            }
            else
            {
                found = ELF64_ST_TYPE(sym.st_info) == STT_FUNC && sym.st_size > 0 && sym.st_value >= next_text;
                next_text = sym.st_value + sym.st_size;
            }
            break;
        }
        ok = found;
    }
    return ok;
}

// A language mode for the tests (#3592): CDirectRequest's fields of the same names.
typedef struct CDirectTestMode CDirectTestMode;
struct CDirectTestMode
{
    bool c23;
    bool strict_iso;
    bool no_gnu_keywords;
    bool trigraphs;
    uint8_t raw_strings;
    const char* predefines_path; // a predefines file (--predefines) instead of the minimal text
    bool warnings;               // the warnings' checks on, as without -w (#3667); -w otherwise
    uint32_t scan_step;          // the blocks pass A takes a step (FastPP.scan_step), or 0 for its own; the tokens' tests only
    bool by_content;             // the tokens' tests only: a name's, a string's and a pooled number's data by its content
    bool main_text;              // the tokens' tests only: the text is the unit's main file's (its definitions are read
                                 // where they stand), not a file before it (they wait where they can)
    const char* predefines;      // the tokens' tests only: a predefines' text of `predefines_length` bytes, run first
    uint64_t predefines_length;
};

static bool c_direct_test_compile_source_with(const char* source, const char* obj_path, int expected_status, const char* const* directories,
                                              uint32_t directory_count, bool keep, uint32_t* out_text_len, uint32_t* out_sym_count,
                                              uint64_t* out_header_end, const CDirectExpectedSymbol* expected, const void* expected_rodata, size_t expected_bytes,
                                              CDirectTestMode mode);

static bool c_direct_test_compile_mode(const char* source, const char* obj_path, int expected_status, uint32_t* out_text_len, uint32_t* out_sym_count,
                                       CDirectTestMode mode)
{
    return c_direct_test_compile_source_with(source, obj_path, expected_status, NULL, 0, false, out_text_len, out_sym_count, NULL, NULL, NULL, 0, mode);
}

static bool c_direct_test_compile_source(const char* source, const char* obj_path, int expected_status,
                                         uint32_t* out_text_len, uint32_t* out_sym_count)
{
    return c_direct_test_compile_source_with(source, obj_path, expected_status, NULL, 0, false, out_text_len, out_sym_count, NULL, NULL, NULL, 0, (CDirectTestMode){ 0 });
}

// A valid source's object, left at `obj_path` over what is there, with angled includes searched in `directories`;
// `*out_header_end` is where the object's section headers end, which is where the file must.
static bool c_direct_test_compile_source_keep(const char* source, const char* obj_path, const char* const* directories, uint32_t directory_count,
                                              uint32_t* out_text_len, uint32_t* out_sym_count, uint64_t* out_header_end)
{
    return c_direct_test_compile_source_with(source, obj_path, 0, directories, directory_count, true, out_text_len, out_sym_count, out_header_end, NULL, NULL, 0, (CDirectTestMode){ 0 });
}

static bool c_direct_test_compile_source_with(const char* source, const char* obj_path, int expected_status, const char* const* directories,
                                              uint32_t directory_count, bool keep, uint32_t* out_text_len, uint32_t* out_sym_count,
                                              uint64_t* out_header_end, const CDirectExpectedSymbol* expected, const void* expected_rodata, size_t expected_bytes,
                                              CDirectTestMode mode)
{
    char src_path[256];
    snprintf(src_path, sizeof(src_path), "/tmp/buster_direct_test_%d.c", (int)getpid());
    FILE* f = fopen(src_path, "wb");
    if (f == NULL) { return false; }
    const size_t slen = strlen(source);
    const bool wrote = fwrite(source, 1, slen, f) == slen;
    fclose(f);
    if (!wrote) { unlink(src_path); return false; }

    if (!keep)
    {
        unlink(obj_path);
    }
    static const uint8_t system_directories[8] = { 1, 1, 1, 1, 1, 1, 1, 1 };
    static const char minimal_predefs[] =
        "#define __x86_64__ 1\n"
        "#define __LP64__ 1\n"
        "#define __STDC__ 1\n"
        "#define __STDC_VERSION__ 201710L\n"
        "#define __SIZE_TYPE__ unsigned long\n"
        "#define __PTRDIFF_TYPE__ long\n"
        "#define __INT64_TYPE__ long\n"
        "#define __UINT64_TYPE__ unsigned long\n";
    const CDirectRequest req = {
        .input_path = src_path,
        .output_path = obj_path,
        .predefines_text = mode.predefines_path == NULL ? minimal_predefs : NULL,
        .predefines_length = mode.predefines_path == NULL ? (uint32_t)(sizeof(minimal_predefs) - 1u) : 0u,
        .flt_eval_method = 0,
        .predefines_path = mode.predefines_path,
        .directories = directories,
        .directory_system = system_directories,
        .directory_count = directory_count <= 8u ? directory_count : 0u,
        .pic = true,
        .unwind_tables = true,
        .unsigned_char = false,
        .c23 = mode.c23,
        .strict_iso = mode.strict_iso,
        .no_gnu_keywords = mode.no_gnu_keywords,
        .trigraphs = mode.trigraphs,
        .raw_strings = mode.raw_strings,
        .quiet = !mode.warnings,
        .release = true,
    };
    const int st = c_direct_try_compile(&req);
    unlink(src_path);
    if (st != expected_status)
    {
        unlink(obj_path);
        return false;
    }
    if (expected_status == 1)
    {
        // Bailout MUST NOT create output file!
        const bool exists = access(obj_path, F_OK) == 0;
        if (exists) { unlink(obj_path); }
        return !exists;
    }

    // Validate ELF64 header + symtab invariants on emitted .o
    FILE* ef = fopen(obj_path, "rb");
    if (ef == NULL) { return false; }
    fseek(ef, 0, SEEK_END);
    const long fsz = ftell(ef);
    fseek(ef, 0, SEEK_SET);
    if (fsz < (long)sizeof(Elf64_Ehdr)) { fclose(ef); unlink(obj_path); return false; }
    uint8_t* buf = (uint8_t*)malloc((size_t)fsz);
    if (buf == NULL || fread(buf, 1, (size_t)fsz, ef) != (size_t)fsz) { free(buf); fclose(ef); unlink(obj_path); return false; }
    fclose(ef);
    if (!keep)
    {
        unlink(obj_path);
    }

    const Elf64_Ehdr* eh = (const Elf64_Ehdr*)buf;
    bool valid = eh->e_ident[0] == 0x7fu && eh->e_ident[1] == 'E' && eh->e_ident[2] == 'L' && eh->e_ident[3] == 'F' &&
                 eh->e_ident[4] == ELFCLASS64 && eh->e_type == ET_REL && eh->e_machine == EM_X86_64 &&
                 eh->e_shoff + (uint64_t)eh->e_shnum * sizeof(Elf64_Shdr) <= (uint64_t)fsz;
    uint32_t text_len = 0;
    uint32_t sym_count = 0;
    bool matched = expected == NULL;
    if (valid)
    {
        const Elf64_Shdr* sh = (const Elf64_Shdr*)(buf + eh->e_shoff);
        if (expected_rodata != NULL)
        {
            valid = FSEC_RODATA < eh->e_shnum && sh[FSEC_RODATA].sh_size == expected_bytes &&
                    sh[FSEC_RODATA].sh_offset <= (uint64_t)fsz &&
                    expected_bytes <= (uint64_t)fsz - sh[FSEC_RODATA].sh_offset &&
                    memcmp(buf + sh[FSEC_RODATA].sh_offset, expected_rodata, expected_bytes) == 0;
        }
        for (uint16_t i = 0; i < eh->e_shnum; i += 1)
        {
            if (sh[i].sh_type == SHT_PROGBITS && (sh[i].sh_flags & SHF_EXECINSTR) != 0)
            {
                text_len = (uint32_t)sh[i].sh_size;
            }
            if (sh[i].sh_type == SHT_SYMTAB)
            {
                if (sh[i].sh_offset > (uint64_t)fsz || sh[i].sh_size > (uint64_t)fsz - sh[i].sh_offset)
                {
                    valid = false;
                    break;
                }
                if (expected != NULL) { matched = c_direct_test_symbols(buf, (size_t)fsz, sh, eh->e_shnum, sh + i, expected); }
                sym_count = (uint32_t)(sh[i].sh_size / sizeof(Elf64_Sym));
                const Elf64_Sym* syms = (const Elf64_Sym*)(buf + sh[i].sh_offset);
                // ELF invariant: all STB_LOCAL symbols MUST appear before sh_info, non-locals at >= sh_info!
                for (uint32_t s = 0; s < sym_count; s += 1)
                {
                    const uint8_t bind = ELF64_ST_BIND(syms[s].st_info);
                    if (s < sh[i].sh_info && bind != STB_LOCAL) { valid = false; }
                    if (s >= sh[i].sh_info && bind == STB_LOCAL) { valid = false; }
                }
            }
        }
    }
    if (out_header_end != NULL) { *out_header_end = valid ? eh->e_shoff + (uint64_t)eh->e_shnum * sizeof(Elf64_Shdr) : 0u; }
    free(buf);
    if (out_text_len != NULL) { *out_text_len = text_len; }
    if (out_sym_count != NULL) { *out_sym_count = sym_count; }
    return valid && matched && (expected_rodata == NULL || sym_count > 0);
}


// The lexer's tests (#2850). A text's tokens must not depend on where its bytes fall in the lexer's 64-byte blocks, nor
// on what separates them: every case's text is lexed at every offset of a block and between spaces, newlines and
// comments, and must give the kinds written here (a number's kind is its value's and is not pinned) and the same data
// each time. An inactive group in the middle is the skipper's part: it must leave no token at any offset either.
#define BUSTER_DIRECT_TEST_NUMBER 0xffu

typedef struct CDirectLexCase CDirectLexCase;
struct CDirectLexCase
{
    const char* text;
    uint8_t count;
    uint8_t kinds[8];
};

static const CDirectLexCase c_direct_lex_cases[] = {
    { "a", 1, { FTOK_IDENT } },
    { "foo_bar1", 1, { FTOK_IDENT } },
    { "an_identifier_of_more_than_sixty_four_bytes_which_no_block_holds_whole_", 1, { FTOK_IDENT } },
    { "an_identifier_of_more_than_two_blocks_xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", 1, { FTOK_IDENT } },
    { "an_identifier_of_more_than_two_hundred_and_fifty_five_bytes_xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", 1, { FTOK_IDENT } },
    { "int", 1, { FTOK_KW_INT } },
    { "return", 1, { FTOK_KW_RETURN } },
    // glibc's assert under NDEBUG, `(__ASSERT_VOID_CAST (0))`, in the window's text: an empty statement when it stands alone, and
    // `((void)0)` elsewhere. (A file's last 80 bytes are fast_lex_one's, which expands it in full: these cases
    // stand in the first half for that.)
    { "{ CHECK(a > b); }", 3, { FTOK_LBRACE, FTOK_SEMI, FTOK_RBRACE } },
    { "RETAINED(a);", 7, { FTOK_LPAREN, FTOK_IDENT, FTOK_LPAREN, BUSTER_DIRECT_TEST_NUMBER, FTOK_RPAREN, FTOK_RPAREN, FTOK_SEMI } },
    { ", CHECK(a);", 8, { FTOK_COMMA, FTOK_LPAREN, FTOK_LPAREN, FTOK_KW_VOID, FTOK_RPAREN, BUSTER_DIRECT_TEST_NUMBER, FTOK_RPAREN, FTOK_SEMI } },
    { "CHECK(a)", 6, { FTOK_LPAREN, FTOK_LPAREN, FTOK_KW_VOID, FTOK_RPAREN, BUSTER_DIRECT_TEST_NUMBER, FTOK_RPAREN } },
    { "0", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "42", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "0x1F", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "10UL", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "123456789012", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "1.5", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { ".5", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "1.", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "1e5", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "1e-6", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "1E+5", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "0x1p-3", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "2.5e+3f", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "1-2", 3, { BUSTER_DIRECT_TEST_NUMBER, FTOK_MINUS, BUSTER_DIRECT_TEST_NUMBER } },
    { "e+1", 3, { FTOK_IDENT, FTOK_PLUS, BUSTER_DIRECT_TEST_NUMBER } },
    { "x.y", 3, { FTOK_IDENT, FTOK_DOT, FTOK_IDENT } },
    { "f(1.5,.25)", 6, { FTOK_IDENT, FTOK_LPAREN, BUSTER_DIRECT_TEST_NUMBER, FTOK_COMMA, BUSTER_DIRECT_TEST_NUMBER, FTOK_RPAREN } },
    { "...", 1, { FTOK_ELLIPSIS } },
    { ".", 1, { FTOK_DOT } },
    { "(...)", 3, { FTOK_LPAREN, FTOK_ELLIPSIS, FTOK_RPAREN } },
    { "<<=", 1, { FTOK_SHL_ASSIGN } },
    { ">>=", 1, { FTOK_SHR_ASSIGN } },
    { "<<", 1, { FTOK_LSHIFT } },
    { ">>", 1, { FTOK_RSHIFT } },
    { "<=", 1, { FTOK_LE } },
    { ">=", 1, { FTOK_GE } },
    { "==", 1, { FTOK_EQ } },
    { "!=", 1, { FTOK_NE } },
    { "->", 1, { FTOK_ARROW } },
    { "++", 1, { FTOK_INC } },
    { "--", 1, { FTOK_DEC } },
    { "+=", 1, { FTOK_ADD_ASSIGN } },
    { "-=", 1, { FTOK_SUB_ASSIGN } },
    { "*=", 1, { FTOK_MUL_ASSIGN } },
    { "/=", 1, { FTOK_DIV_ASSIGN } },
    { "%=", 1, { FTOK_MOD_ASSIGN } },
    { "&=", 1, { FTOK_AND_ASSIGN } },
    { "|=", 1, { FTOK_OR_ASSIGN } },
    { "^=", 1, { FTOK_XOR_ASSIGN } },
    { "&&", 1, { FTOK_LAND } },
    { "||", 1, { FTOK_LOR } },
    { "+ - * / % & |", 7, { FTOK_PLUS, FTOK_MINUS, FTOK_STAR, FTOK_SLASH, FTOK_PERCENT, FTOK_AMP, FTOK_PIPE } },
    { "^ ~ ! < > = ?", 7, { FTOK_CARET, FTOK_TILDE, FTOK_BANG, FTOK_LT, FTOK_GT, FTOK_ASSIGN, FTOK_QUESTION } },
    { ": ; , ( ) [ ]", 7, { FTOK_COLON, FTOK_SEMI, FTOK_COMMA, FTOK_LPAREN, FTOK_RPAREN, FTOK_LBRACKET, FTOK_RBRACKET } },
    { "{}", 2, { FTOK_LBRACE, FTOK_RBRACE } },
    { "i++==j", 4, { FTOK_IDENT, FTOK_INC, FTOK_EQ, FTOK_IDENT } },
    { "a+++b", 4, { FTOK_IDENT, FTOK_INC, FTOK_PLUS, FTOK_IDENT } },
    { "a---b", 4, { FTOK_IDENT, FTOK_DEC, FTOK_MINUS, FTOK_IDENT } },
    { "p->q", 3, { FTOK_IDENT, FTOK_ARROW, FTOK_IDENT } },
    { "x<<=1", 3, { FTOK_IDENT, FTOK_SHL_ASSIGN, BUSTER_DIRECT_TEST_NUMBER } },
    { "y>>=2", 3, { FTOK_IDENT, FTOK_SHR_ASSIGN, BUSTER_DIRECT_TEST_NUMBER } },
    { "a<<b", 3, { FTOK_IDENT, FTOK_LSHIFT, FTOK_IDENT } },
    { "a<<==b", 4, { FTOK_IDENT, FTOK_SHL_ASSIGN, FTOK_ASSIGN, FTOK_IDENT } },
    { "a->>b", 4, { FTOK_IDENT, FTOK_ARROW, FTOK_GT, FTOK_IDENT } },
    { "a>>>=b", 4, { FTOK_IDENT, FTOK_RSHIFT, FTOK_GE, FTOK_IDENT } },
    { "a&&&b", 4, { FTOK_IDENT, FTOK_LAND, FTOK_AMP, FTOK_IDENT } },
    { "a|=b||c", 5, { FTOK_IDENT, FTOK_OR_ASSIGN, FTOK_IDENT, FTOK_LOR, FTOK_IDENT } },
    { "*p++=c", 5, { FTOK_STAR, FTOK_IDENT, FTOK_INC, FTOK_ASSIGN, FTOK_IDENT } },
    { "a/b", 3, { FTOK_IDENT, FTOK_SLASH, FTOK_IDENT } },
    { "a/=b", 3, { FTOK_IDENT, FTOK_DIV_ASSIGN, FTOK_IDENT } },
    { "a/*c*/b", 2, { FTOK_IDENT, FTOK_IDENT } },
    { "a/**/+/***/b", 3, { FTOK_IDENT, FTOK_PLUS, FTOK_IDENT } },
    { "a/*/ b */c", 2, { FTOK_IDENT, FTOK_IDENT } },
    { "x/ *y/**/", 4, { FTOK_IDENT, FTOK_SLASH, FTOK_STAR, FTOK_IDENT } },
    { "a*/**/b", 3, { FTOK_IDENT, FTOK_STAR, FTOK_IDENT } },
    { "\"str\"", 1, { FTOK_STR_LIT } },
    { "\"a\\\"b/*\"", 1, { FTOK_STR_LIT } },
    { "\"\"", 1, { FTOK_STR_LIT } },
    { "'c'", 1, { FTOK_CHAR_LIT } },
    { "'\\n'", 1, { FTOK_CHAR_LIT } },
    { "'\\''", 1, { FTOK_CHAR_LIT } },
    { "'\"'", 1, { FTOK_CHAR_LIT } },
    { "'\\x41'", 1, { FTOK_CHAR_LIT } },
    { "123\"s\"'c'", 3, { BUSTER_DIRECT_TEST_NUMBER, FTOK_STR_LIT, FTOK_CHAR_LIT } },
    { "s[1]='a';", 7, { FTOK_IDENT, FTOK_LBRACKET, BUSTER_DIRECT_TEST_NUMBER, FTOK_RBRACKET, FTOK_ASSIGN, FTOK_CHAR_LIT, FTOK_SEMI } },
    { "u8\"x\"", 1, { FTOK_STR_LIT } },
    { "L'x'", 1, { FTOK_CHAR_LIT } },
    { "\"caf\xc3\xa9\"", 1, { FTOK_STR_LIT } },
    { "a /* caf\xc3\xa9 */ b", 2, { FTOK_IDENT, FTOK_IDENT } },
    { "x = 1 \\\n + 2;", 6, { FTOK_IDENT, FTOK_ASSIGN, BUSTER_DIRECT_TEST_NUMBER, FTOK_PLUS, BUSTER_DIRECT_TEST_NUMBER, FTOK_SEMI } },
    { "a@b", 3, { FTOK_IDENT, FTOK_PP_OTHER, FTOK_IDENT } },
    { "a<\xbd" "b", 4, { FTOK_IDENT, FTOK_LT, FTOK_PP_OTHER, FTOK_IDENT } },
    { "a+\xab-\xad", 5, { FTOK_IDENT, FTOK_PLUS, FTOK_PP_OTHER, FTOK_MINUS, FTOK_PP_OTHER } },
    { "1.e2", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "a.b.c", 5, { FTOK_IDENT, FTOK_DOT, FTOK_IDENT, FTOK_DOT, FTOK_IDENT } },
    { "a<<<=b", 4, { FTOK_IDENT, FTOK_LSHIFT, FTOK_LE, FTOK_IDENT } },
    { "x+++++y", 5, { FTOK_IDENT, FTOK_INC, FTOK_INC, FTOK_PLUS, FTOK_IDENT } },
    { "TWO", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "ID(q)", 1, { FTOK_IDENT } },
    { "EMPTY", 0, { 0 } },
    { "F(1,2)", 3, { BUSTER_DIRECT_TEST_NUMBER, FTOK_PLUS, BUSTER_DIRECT_TEST_NUMBER } },
    { "F ( a , ( b , c ) )", 7, { FTOK_IDENT, FTOK_PLUS, FTOK_LPAREN, FTOK_IDENT, FTOK_COMMA, FTOK_IDENT, FTOK_RPAREN } },
    { "STR(x y)", 1, { FTOK_STR_LIT } },
    { "CAT(a,b)", 1, { FTOK_IDENT } },
    { "CAT(<,<=)", 1, { FTOK_SHL_ASSIGN } },
    { "ID(ID(TWO))", 1, { BUSTER_DIRECT_TEST_NUMBER } },
    { "last", 1, { FTOK_IDENT } },
};

static bool c_direct_test_kind_is_number(uint8_t kind)
{
    return kind == FTOK_INT_LIT || kind == FTOK_FLOAT_LIT || kind == FTOK_INT_U32 || kind == FTOK_INT_I64 || kind == FTOK_INT_U64 ||
           kind == FTOK_FLOAT32 || kind == FTOK_FLOAT80;
}

// The preprocessor's tokens of `text`, at most `capacity` of them.
static bool c_direct_test_tokens_mode(const char* text, uint64_t length, uint8_t* kinds, uint32_t* data, uint32_t capacity, uint32_t* out_count, bool small,
                                      CDirectTestMode mode)
{
    FastArena arena = { 0 };
    FastArena scratch = { 0 };
    bool ok = fast_arena_init(&arena, UINT64_C(32) * 1024u * 1024u, true) && fast_arena_init(&scratch, UINT64_C(6) * 1024u * 1024u, true);
    if (ok)
    {
        FastPP* pp = (FastPP*)fast_arena_alloc(&scratch, sizeof(FastPP), 64);
        ok = pp != NULL && fast_pp_init(pp, &arena, &scratch, small);
        if (ok)
        {
            fast_pp_set_language(pp, mode.c23, mode.strict_iso, mode.no_gnu_keywords, mode.trigraphs, mode.raw_strings);
            pp->scan_step = mode.scan_step != 0 ? mode.scan_step : pp->scan_step;
        }
        if (ok && mode.predefines != NULL)
        {
            pp->in_predefines = true;
            ok = fast_pp_run_buffer(pp, "<predefines>", mode.predefines, mode.predefines_length);
            pp->in_predefines = false;
        }
        if (ok && mode.main_text)
        {
            ok = fast_pp_push_memory(pp, "<test>", (const uint8_t*)text, length, UINT32_MAX, false, false);
            pp->main_serial = ok ? pp->files[pp->file_depth - 1u].serial : 0u;
            ok = ok && fast_pp_drain(pp) && pp->out_count <= capacity;
        }
        else
        {
            ok = ok && fast_pp_run_buffer(pp, "<test>", text, length) && pp->out_count <= capacity;
        }
        if (ok)
        {
            memcpy(kinds, pp->out_kind, pp->out_count);
            memcpy(data, pp->out_data, (size_t)pp->out_count * sizeof(uint32_t));
            *out_count = pp->out_count;
        }
        // A name's IdentId and a literal's place in its pool follow the order the windows met them in, which a macro's
        // expansion between two windows changes: by their content they compare across layouts whose windows differ.
        for (uint32_t i = 0; ok && mode.by_content && i < pp->out_count; i += 1)
        {
            const uint8_t kind = pp->out_kind[i];
            const uint32_t at = pp->out_data[i];
            if (kind == FTOK_IDENT)
            {
                const FastIdentEntry* const entry = pp->idents.entries + at;
                data[i] = (uint32_t)fast_hash_ident((const uint8_t*)pp->idents.strings + entry->str_offset, entry->length);
            }
            else if (kind == FTOK_STR_LIT)
            {
                const FastLitSlice slice = pp->lit_slices[at];
                data[i] = (uint32_t)fast_hash_ident((const uint8_t*)pp->lit_bytes + slice.offset, slice.length) + slice.length + (uint32_t)slice.escaped;
            }
            else if (kind == FTOK_INT_I64 || kind == FTOK_INT_U64 || kind == FTOK_FLOAT_LIT || kind == FTOK_FLOAT80)
            {
                data[i] = (uint32_t)(pp->num_pool[at] ^ (pp->num_pool[at] >> 32));
            }
        }
    }
    fast_arena_destroy(&scratch);
    fast_arena_destroy(&arena);
    return ok;
}

// One layout of the cases' texts: `separator` and `shift` spaces before each, so that each text meets every offset of
// the block that starts after the last comment or literal before it, and an inactive group half way, each of its lines
// after a line of `shift` spaces for the same reason.
static uint32_t c_direct_test_layout(char* buffer, uint32_t shift, const char* separator)
{
    static const char header[] =
        "#define TWO 2\n#define ID(x) x\n#define EMPTY\n#define F(a, b) a+b\n#define STR(x) #x\n#define CAT(a, b) a ## b\n"
        "#define VOID_CAST (void)\n#define CHECK(x) (VOID_CAST (0))\n"
        "#define CHANGING (void)\n#define RETAINED(x) (CHANGING (0))\n#undef CHANGING\n#define CHANGING record_call\n";
    static const char* const inactive[] = {
        "#if 0\n",
        "\"/*\" is no comment: #endif here ends no group\n",
        "#if 1\n",
        "/* a comment is a blank */ #endif\n",
        "/* a comment\n#endif inside it\n*/ 'it's\n",
        "x = '\"'; y = \"//\"; /* \" */\n",
        "a line of text and then the two characters that start a comment /",
        "* #endif\n*/\n",
        "#  if 1\n",
        "#else\n",
        "#  endif // #endif\n",
        "    #if 1\n",
        "\t #endif\n",
        "y = \"a literal, then the two characters that start a comment /",
        "* inside it\";\n",
        "#if 1\n",
        "/* c */\n",
        "#endif\n",
        "#define Q \"an open literal \\\n#endif in a literal that goes on\"\n",
        "text, a quote \" and a backslash at the line's end \\",
        "\n#endif in a literal that goes on\"\n",
        "// a line comment \\\n#endif in a comment that goes on\n",
        "#error don't\n",
        "#endif\n",
    };
    const uint32_t count = (uint32_t)(sizeof(c_direct_lex_cases) / sizeof(c_direct_lex_cases[0]));
    const uint32_t separator_length = (uint32_t)strlen(separator);
    uint32_t length = (uint32_t)(sizeof(header) - 1u);
    memcpy(buffer, header, length);
    for (uint32_t i = 0; i < count; i += 1)
    {
        const uint32_t text_length = (uint32_t)strlen(c_direct_lex_cases[i].text);
        memcpy(buffer + length, separator, separator_length);
        length += separator_length;
        memset(buffer + length, ' ', shift);
        length += shift;
        memcpy(buffer + length, c_direct_lex_cases[i].text, text_length);
        length += text_length;
        if (i == count / 2u)
        {
            buffer[length++] = '\n';
            for (uint32_t j = 0; j < sizeof(inactive) / sizeof(inactive[0]); j += 1)
            {
                const uint32_t line_length = (uint32_t)strlen(inactive[j]);
                // A line of spaces before a line, but not inside one that is given in two parts.
                if (j == 0 || inactive[j - 1u][strlen(inactive[j - 1u]) - 1u] == '\n')
                {
                    memset(buffer + length, ' ', shift);
                    length += shift;
                    buffer[length++] = '\n';
                }
                memcpy(buffer + length, inactive[j], line_length);
                length += line_length;
            }
        }
    }
    buffer[length++] = '\n';
    return length;
}

// The class table against the tables it restates.
static bool c_direct_test_tokens_sized(const char* text, uint64_t length, uint8_t* kinds, uint32_t* data, uint32_t capacity, uint32_t* out_count, bool small)
{
    return c_direct_test_tokens_mode(text, length, kinds, data, capacity, out_count, small, (CDirectTestMode){ 0 });
}

static bool c_direct_test_tokens(const char* text, uint64_t length, uint8_t* kinds, uint32_t* data, uint32_t capacity, uint32_t* out_count)
{
    return c_direct_test_tokens_sized(text, length, kinds, data, capacity, out_count, false);
}

// Whether every used slot of the names' table is where a lookup finds it (no empty slot between its key's bucket and
// its place), names an interned name whose entry points back at it, and has that name's token's kind; and every name
// has a slot.
static bool c_direct_test_table_consistent(const FastIdentTable* t)
{
    const uint32_t slot_count = 2u << t->bucket_bits;
    bool ok = t->bucket_shift == 64u - t->bucket_bits;
    uint32_t used = 0;
    for (uint32_t i = 0; ok && i < slot_count; i += 1)
    {
        const FastNameSlot* slot = t->slots + i;
        if (slot->k0 != 0)
        {
            const FastIdentEntry* entry = t->entries + slot->id;
            used += 1u;
            ok = slot->id != 0 && slot->id <= t->count && entry->slot == i && slot->base_kind == (entry->kw_kind != 0 ? entry->kw_kind : FTOK_IDENT) &&
                 ((slot->k1 & BUSTER_FIDENT_LONG_MARK) != 0) == (entry->length > 16u);
            for (uint32_t at = 2u * (uint32_t)(fast_ident_key_hash(slot->k0, slot->k1) >> t->bucket_shift); ok && at != i; at = (at + 1u) & (slot_count - 1u))
            {
                ok = t->slots[at].k0 != 0;
            }
        }
    }
    return ok && used == t->count;
}

// A name of each of the lookup's three lengths by `kind`: up to eight bytes, nine to sixteen, and more.
static uint32_t c_direct_test_growth_name(char* name, uint32_t kind, uint32_t i)
{
    static const char* const formats[3] = { "n%u", "mid_name_%u", "a_name_of_more_than_16_bytes_%u" };
    return (uint32_t)snprintf(name, 64, formats[kind], i);
}

// A small unit's names' table (#3592, #3703): it doubles as its names reach five eighths of its slots, from its 2^11
// buckets to a large unit's 2^15 over 36,000 names, each name keeps its IdentId and is found where the growth put it,
// and a unit's tokens are the same from the small table and from the full one.
static bool c_direct_test_ident_growth(void)
{
    enum { names = 36000, capacity = 2 * names + 64, text_size = 2 * names * 40 };
    bool ok = true;
    // Three phases: each of the three lengths meets each growth in one of them.
    for (uint32_t phase = 0; ok && phase < 3u; phase += 1)
    {
        FastArena arena = { 0 };
        ok = fast_arena_init(&arena, UINT64_C(32) * 1024u * 1024u, true);
        FastIdentTable table;
        ok = ok && fast_ident_init(&table, &arena, true);
        ok = ok && table.bucket_bits == BUSTER_FIDENT_SMALL_BUCKET_BITS && c_direct_test_table_consistent(&table);
        if (ok)
        {
            const uint32_t seeded = table.count;
            uint32_t* ids = (uint32_t*)fast_arena_alloc(&arena, names * sizeof(uint32_t), 64);
            uint32_t growths = 0;
            ok = ids != NULL && seeded < (2u << BUSTER_FIDENT_SMALL_BUCKET_BITS) / 8u * 5u && seeded + names < BUSTER_FIDENT_MAX_IDS;
            for (uint32_t i = 0; ok && i < names; i += 1)
            {
                char name[80] = { 0 };
                const uint32_t length = c_direct_test_growth_name(name, (i + phase) % 3u, i);
                uint8_t kind = 0;
                const uint32_t before_bits = table.bucket_bits;
                // The name that finds the table at its limit doubles it first.
                const bool grows = table.count >= table.grow_at;
                ids[i] = fast_ident_lookup(&table, (const uint8_t*)name, length, &kind);
                ok = ids[i] == seeded + i + 1u && kind == FTOK_IDENT && table.bucket_bits == before_bits + (grows ? 1u : 0u) &&
                     table.grow_at == (table.bucket_bits < BUSTER_FIDENT_MAX_BUCKET_BITS ? (2u << table.bucket_bits) / 8u * 5u : UINT32_MAX);
                if (grows)
                {
                    ok = ok && c_direct_test_table_consistent(&table);
                    growths += 1u;
                }
            }
            ok = ok && growths == BUSTER_FIDENT_BUCKET_BITS - BUSTER_FIDENT_SMALL_BUCKET_BITS && table.bucket_bits == BUSTER_FIDENT_BUCKET_BITS &&
                 c_direct_test_table_consistent(&table);
            // Every name again: the same id by the lookup of a text's name and by the interner's, which reads no byte
            // past the name.
            for (uint32_t i = 0; ok && i < names; i += 1)
            {
                char name[80] = { 0 };
                const uint32_t length = c_direct_test_growth_name(name, (i + phase) % 3u, i);
                uint8_t kind = 0;
                ok = fast_ident_lookup(&table, (const uint8_t*)name, length, &kind) == ids[i] && kind == FTOK_IDENT &&
                     fast_ident_intern(&table, (const uint8_t*)name, length) == ids[i];
            }
            ok = ok && table.count == seeded + names;
        }
        fast_arena_destroy(&arena);
    }

    // Without room for a larger table the small one stays and is not asked to grow again: it takes names up to seven
    // eighths of its slots, so that a lookup always meets an empty one, and refuses the next.
    FastArena tight = { 0 };
    ok = ok && fast_arena_init(&tight, UINT64_C(4) * 1024u * 1024u, true);
    if (ok)
    {
        FastIdentTable stays;
        ok = fast_ident_init(&stays, &tight, true);
        const FastNameSlot* const slots = stays.slots;
        const uint32_t limit = (2u << BUSTER_FIDENT_SMALL_BUCKET_BITS) / 8u * 7u;
        tight.used = tight.reserved;
        uint32_t taken = 0;
        uint32_t refused = 0;
        // More names than the limit leaves room for, whatever the seeds took.
        const uint32_t asked = limit + 64u;
        for (uint32_t i = 0; ok && i < asked; i += 1)
        {
            char name[80] = { 0 };
            const uint32_t length = c_direct_test_growth_name(name, i % 3u, i);
            const uint32_t id = fast_ident_intern(&stays, (const uint8_t*)name, length);
            taken += id != 0;
            refused += id == 0;
            ok = (id != 0) == (stays.count < limit && refused == 0) || (id == 0 && stays.count == limit - 1u);
        }
        ok = ok && stays.slots == slots && stays.grow_at == UINT32_MAX && stays.bucket_bits == BUSTER_FIDENT_SMALL_BUCKET_BITS && stays.count == limit - 1u &&
             refused != 0 && taken + refused == asked && c_direct_test_table_consistent(&stays);
    }
    fast_arena_destroy(&tight);

    // A unit of 72,000 identifier tokens gives the same kinds and ids from both sizes.
    char* text = (char*)malloc(text_size);
    uint8_t* kinds = (uint8_t*)malloc(2 * capacity);
    uint32_t* data = (uint32_t*)malloc(2 * capacity * sizeof(uint32_t));
    ok = ok && text != NULL && kinds != NULL && data != NULL;
    if (ok)
    {
        uint64_t length = 0;
        for (uint32_t pass = 0; pass < 2u; pass += 1)
        {
            for (uint32_t i = 0; i < names; i += 1)
            {
                length += (uint64_t)snprintf(text + length, 40, i % 3u == 2u ? "a_name_of_more_than_16_bytes_%u\n" : "n%u ", i);
            }
        }
        uint32_t small_count = 0;
        uint32_t full_count = 0;
        ok = c_direct_test_tokens_sized(text, length, kinds, data, capacity, &small_count, true) &&
             c_direct_test_tokens_sized(text, length, kinds + capacity, data + capacity, capacity, &full_count, false);
        ok = ok && small_count == 2u * names && full_count == small_count && memcmp(kinds, kinds + capacity, small_count) == 0 &&
             memcmp(data, data + capacity, (size_t)small_count * sizeof(uint32_t)) == 0;
        for (uint32_t i = 0; ok && i < names; i += 1)
        {
            ok = kinds[i] == FTOK_IDENT && data[i] == data[i + names];
        }
    }
    free(data);
    free(kinds);
    free(text);
    return ok;
}

// The kilobytes of this process's mappings that are advised against huge pages (`nh` in /proc/self/smaps), and its
// resident pages that are no file's (/proc/self/statm: a child's code pages become resident as it runs them).
static uint64_t c_direct_test_base_page_kilobytes(void)
{
    uint64_t total = 0;
    FILE* maps = fopen("/proc/self/smaps", "r");
    if (maps != NULL)
    {
        char line[1024];
        uint64_t size = 0;
        while (fgets(line, sizeof(line), maps) != NULL)
        {
            if (strncmp(line, "Size:", 5) == 0)
            {
                size = strtoull(line + 5, NULL, 10);
            }
            else if (strncmp(line, "VmFlags:", 8) == 0 && strstr(line, " nh") != NULL)
            {
                total += size;
            }
        }
        fclose(maps);
    }
    return total;
}

static uint64_t c_direct_test_resident_pages(void)
{
    uint64_t resident = 0;
    FILE* statm = fopen("/proc/self/statm", "r");
    if (statm != NULL)
    {
        unsigned long long size = 0;
        unsigned long long pages = 0;
        unsigned long long shared = 0;
        if (fscanf(statm, "%llu %llu %llu", &size, &pages, &shared) == 3 && pages >= shared)
        {
            resident = pages - shared;
        }
        fclose(statm);
    }
    return resident;
}

// One unit compiled in a child process that keeps its arenas (`release` false): `padding` bytes of comment, then 600
// declarations. Returns whether the compile's arenas were advised base pages as `small` says, and for a small unit
// whether the compile added under 150 resident pages. The original 24-byte cache slots measured 72 pages with
// small tables and 194 with full tables, as 600 names touched pages across both the cache and the hash table.
static bool c_direct_test_unit_pages(uint64_t padding, bool small)
{
    char src_path[256];
    char obj_path[256];
    snprintf(src_path, sizeof(src_path), "/tmp/buster_direct_pages_%d.c", (int)getpid());
    snprintf(obj_path, sizeof(obj_path), "/tmp/buster_direct_pages_%d.o", (int)getpid());
    bool ok = false;
    FILE* source = fopen(src_path, "wb");
    if (source != NULL)
    {
        ok = true;
        if (padding != 0)
        {
            ok = fputs("/*", source) >= 0;
            for (uint64_t i = 0; ok && i < padding; i += 64)
            {
                ok = fputs("                                                               \n", source) >= 0;
            }
            ok = ok && fputs("*/\n", source) >= 0;
        }
        for (uint32_t i = 0; ok && i < 600u; i += 1)
        {
            ok = fprintf(source, "extern int declared_name_%u;\n", i) > 0;
        }
        ok = ok && fputs("int add(int a, int b) { return a + b + declared_name_7; }\n", source) >= 0;
        ok = fclose(source) == 0 && ok;
    }
    struct stat st;
    ok = ok && stat(src_path, &st) == 0 && ((uint64_t)st.st_size < BUSTER_FDIRECT_LARGE_UNIT_BYTES) == small;
    if (ok)
    {
        fflush(NULL);
        const pid_t child = fork();
        if (child == 0)
        {
            static const char predefines[] = "#define __x86_64__ 1\n#define __LP64__ 1\n#define __STDC__ 1\n#define __STDC_VERSION__ 201710L\n";
            const CDirectRequest request = {
                .input_path = src_path,
                .output_path = obj_path,
                .predefines_text = predefines,
                .predefines_length = (uint32_t)(sizeof(predefines) - 1u),
                .pic = true,
                .unwind_tables = true,
                .quiet = true,
                .release = false,
            };
            const bool advice = access("/sys/kernel/mm/transparent_hugepage/enabled", F_OK) == 0;
            const uint64_t advised_before = c_direct_test_base_page_kilobytes();
            const uint64_t resident_before = c_direct_test_resident_pages();
            const int status = c_direct_try_compile(&request);
            const uint64_t resident = c_direct_test_resident_pages() - resident_before;
            const uint64_t advised = c_direct_test_base_page_kilobytes() - advised_before;
            const uint64_t arenas = (UINT64_C(32) + UINT64_C(6)) * 1024u;
            bool child_ok = status == 0;
            child_ok = child_ok && (!advice || advised == (small ? arenas : 0u));
            child_ok = child_ok && (!small || resident < 150u);
            if (!child_ok)
            {
                fprintf(stderr, "test-direct: a %s unit: status %d, %llu resident pages added, %llu KB advised base pages\n", small ? "small" : "large", status,
                        (unsigned long long)resident, (unsigned long long)advised);
            }
            fflush(NULL);
            _exit(child_ok ? 0 : 1);
        }
        int status = 0;
        ok = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    unlink(src_path);
    unlink(obj_path);
    return ok;
}

// A small unit's start (#3592): a unit below BUSTER_FDIRECT_LARGE_UNIT_BYTES takes base pages and small tables, one at
// that size takes the pages the host gives and the full tables.
static bool c_direct_test_small_unit(void)
{
    // A sanitizer's runtime maps and advises memory of its own while the unit compiles.
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
    const bool counted = false;
#else
    const bool counted = true;
#endif
    return !counted || (c_direct_test_unit_pages(0, true) && c_direct_test_unit_pages(BUSTER_FDIRECT_LARGE_UNIT_BYTES, false));
}

// ---------------------------------------------------------------------------------------------------------------------
// The language modes (#3592): -std=c99, c11, c17 and c23, -trigraphs, -fno-asm and -w

// The trigraph scan at every offset of its blocks: each of the nine trigraphs, and "??" before a byte that makes none, at
// offsets 0 to 130 of texts that end right after it, a byte later and 70 bytes later, so that its three bytes meet both
// loads' block ends and the last block's masks; none past a text's end, however close, at the end of a page whose next
// page is unmapped, where a load not masked to the text faults.
static bool c_direct_test_trigraph_scan(void)
{
    static const char thirds[] = "=(/)'<!>-";
    static const char others[] = "?a0 \n\"\\*.#`~";
    const uint32_t third_count = (uint32_t)(sizeof(thirds) - 1u);
    const uint32_t other_count = (uint32_t)(sizeof(others) - 1u);
    uint8_t buffer[256];
    bool ok = true;
    for (uint32_t at = 0; ok && at <= 130u; at += 1)
    {
        for (uint32_t tail = 0; ok && tail < 3u; tail += 1)
        {
            const uint32_t extra = tail == 0 ? 0u : tail == 1 ? 1u : 70u;
            for (uint32_t c = 0; ok && c < third_count + other_count; c += 1)
            {
                const bool trigraph = c < third_count;
                memset(buffer, 'x', sizeof(buffer));
                buffer[at] = '?';
                buffer[at + 1u] = '?';
                buffer[at + 2u] = (uint8_t)(trigraph ? thirds[c] : others[c - third_count]);
                ok = fast_has_trigraph(buffer, at + 3u + extra) == trigraph && !fast_has_trigraph(buffer, at + 2u) && !fast_has_trigraph(buffer, at + 1u);
            }
        }
    }
    // "???" before "=" holds a trigraph a byte in, and "?" "?=" split by any byte none, nor a lone '?' two bytes
    // before one of the nine.
    ok = ok && fast_has_trigraph((const uint8_t*)"x??" "?=", 5) && !fast_has_trigraph((const uint8_t*)"?x?=?", 5) && !fast_has_trigraph((const uint8_t*)"", 0) &&
         !fast_has_trigraph((const uint8_t*)"?x=", 3) && !fast_has_trigraph((const uint8_t*)"x?x(x", 5);
    const long page = sysconf(_SC_PAGESIZE);
    uint8_t* pages = page > 0 ? (uint8_t*)mmap(NULL, (size_t)page * 2u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) : (uint8_t*)MAP_FAILED;
    ok = ok && pages != (uint8_t*)MAP_FAILED && mprotect(pages + page, (size_t)page, PROT_NONE) == 0;
    for (uint32_t length = 1; ok && length <= 130u; length += 1)
    {
        uint8_t* text = pages + page - length;
        memset(text, '?', length);
        ok = !fast_has_trigraph(text, length);
        text[length - 1u] = '=';
        ok = ok && fast_has_trigraph(text, length) == (length >= 3u);
    }
    if (pages != (uint8_t*)MAP_FAILED)
    {
        munmap(pages, (size_t)page * 2u);
    }
    return ok;
}

// A text's tokens in a mode against `expected`'s kinds (identifiers' ids aside): `, ## __VA_ARGS__` as clang has it.
static bool c_direct_test_mode_expands(const char* text, const char* expected, CDirectTestMode mode)
{
    enum { capacity = 256 };
    uint8_t kinds[capacity];
    uint32_t data[capacity];
    uint8_t want[capacity];
    uint32_t want_data[capacity];
    uint32_t count = 0;
    uint32_t want_count = 0;
    bool ok = c_direct_test_tokens_mode(text, strlen(text), kinds, data, capacity, &count, false, mode) &&
              c_direct_test_tokens_mode(expected, strlen(expected), want, want_data, capacity, &want_count, false, mode);
    return ok && count == want_count && memcmp(kinds, want, count) == 0;
}

// asm and typeof by mode: keywords with GNU's, identifiers without them but typeof in C23; their __ spellings always.
static bool c_direct_test_mode_keywords(CDirectTestMode mode, const uint8_t* expected)
{
    static const char text[] = "asm typeof __asm__ __typeof__ __asm __typeof";
    uint8_t kinds[16];
    uint32_t data[16];
    uint32_t count = 0;
    const bool ok = c_direct_test_tokens_mode(text, sizeof(text) - 1u, kinds, data, 16u, &count, false, mode);
    return ok && count == 6u && memcmp(kinds, expected, 6) == 0;
}

static bool c_direct_test_language_tokens(void)
{
    static const char macros[] =
        "#define F(x, ...) f(x, ## __VA_ARGS__)\n"
        "#define G(...) g(0, ## __VA_ARGS__)\n"
        "#define H(x, ...) h(1, x ## __VA_ARGS__)\n"
        "#define N(x, rest...) n(x, ## rest)\n"
        "F(1) F(1,) F(1, 2) F(1, 2, 3) G() G( ) G(2) H() H(3) H(,4) N(1) N(1,) N(1, 2)\n";
    // clang 23's -E: a left-out argument drops the comma, an empty one doesn't, one with tokens follows it unpasted, and
    // without GNU's extensions G() keeps it.
    static const char gnu[] = "f(1) f(1,) f(1, 2) f(1, 2, 3) g(0) g(0) g(0,2) h(1) h(1, 3) h(1, 4) n(1) n(1,) n(1, 2)";
    static const char strict[] = "f(1) f(1,) f(1, 2) f(1, 2, 3) g(0,) g(0,) g(0,2) h(1) h(1, 3) h(1, 4) n(1) n(1,) n(1, 2)";
    const CDirectTestMode gnu_mode = { 0 };
    const CDirectTestMode c17 = { .strict_iso = true, .no_gnu_keywords = true, .trigraphs = true };
    const CDirectTestMode c23 = { .c23 = true, .strict_iso = true, .no_gnu_keywords = true };
    const CDirectTestMode gnu_no_asm = { .no_gnu_keywords = true };
    bool ok = c_direct_test_mode_expands(macros, gnu, gnu_mode) && c_direct_test_mode_expands(macros, strict, c17) &&
              c_direct_test_mode_expands(macros, strict, c23) && c_direct_test_mode_expands(macros, gnu, gnu_no_asm);
    const uint8_t all[6] = { FTOK_KW_ASM, FTOK_KW_TYPEOF, FTOK_KW_ASM, FTOK_KW_TYPEOF, FTOK_KW_ASM, FTOK_KW_TYPEOF };
    const uint8_t none[6] = { FTOK_IDENT, FTOK_IDENT, FTOK_KW_ASM, FTOK_KW_TYPEOF, FTOK_KW_ASM, FTOK_KW_TYPEOF };
    const uint8_t typeof_only[6] = { FTOK_IDENT, FTOK_KW_TYPEOF, FTOK_KW_ASM, FTOK_KW_TYPEOF, FTOK_KW_ASM, FTOK_KW_TYPEOF };
    ok = ok && c_direct_test_mode_keywords(gnu_mode, all) && c_direct_test_mode_keywords(c17, none) && c_direct_test_mode_keywords(gnu_no_asm, none) &&
         c_direct_test_mode_keywords(c23, typeof_only) && c_direct_test_mode_keywords((CDirectTestMode){ .c23 = true }, all);
    return ok;
}

// The modes' compiles: a trigraph anywhere, in the unit or a header, leaves the direct path where trigraphs are replaced;
// asm and typeof name objects without GNU's keywords; F(1,) keeps its comma, so `f(1,)` leaves as the error it is; and a
// main that doesn't return int leaves without GNU's extensions, at file scope or in a block, but not a typedef's name.
static bool c_direct_test_language_compiles(const char* obj_path)
{
    const CDirectTestMode gnu = { 0 };
    const CDirectTestMode c17 = { .strict_iso = true, .no_gnu_keywords = true, .trigraphs = true };
    const CDirectTestMode c23 = { .c23 = true, .strict_iso = true, .no_gnu_keywords = true };
    static const char in_string[] = "int g(void) { return (int)sizeof(\"?" "?=\"); }\n";
    static const char in_comment[] = "/* a comment ?" "?/\n */\nint g(void) { return 1; }\n";
    static const char not_one[] = "int g(void) { return (int)sizeof(\"??a ?? =\"); }\n";
    bool ok = c_direct_test_compile_mode(in_string, obj_path, 1, NULL, NULL, c17) && c_direct_test_compile_mode(in_string, obj_path, 0, NULL, NULL, gnu) &&
              c_direct_test_compile_mode(in_string, obj_path, 0, NULL, NULL, c23) && c_direct_test_compile_mode(in_comment, obj_path, 1, NULL, NULL, c17) &&
              c_direct_test_compile_mode(not_one, obj_path, 0, NULL, NULL, c17);
    char header[256];
    char source[512];
    snprintf(header, sizeof(header), "/tmp/buster_direct_trigraph_%d.h", (int)getpid());
    snprintf(source, sizeof(source), "#include \"%s\"\nint g(void) { return G; }\n", header);
    FILE* file = fopen(header, "wb");
    ok = ok && file != NULL && fputs("/* ?" "?! */\n#define G 2\n", file) >= 0;
    ok = file != NULL && fclose(file) == 0 && ok;
    ok = ok && c_direct_test_compile_mode(source, obj_path, 1, NULL, NULL, c17) && c_direct_test_compile_mode(source, obj_path, 0, NULL, NULL, gnu);
    unlink(header);
    static const char keywords[] = "int typeof = 3;\nint asm(int x) { return x + typeof; }\nint g(void) { return asm(4); }\n";
    ok = ok && c_direct_test_compile_mode(keywords, obj_path, 0, NULL, NULL, c17) && c_direct_test_compile_mode(keywords, obj_path, 1, NULL, NULL, gnu) &&
         c_direct_test_compile_mode(keywords, obj_path, 1, NULL, NULL, c23);
    // `__VA_ARGS__ ## __VA_ARGS__` of a comma is two commas, as in clang, and they declare nothing; nor do the other
    // declarators without a name.
    static const char commas[] = "#define G(...) __VA_ARGS__ ## __VA_ARGS__\nG(,)\nint g(void) { return 0; }\n";
    static const char* const nameless[] = {
        "int , x;\n", "int x, ;\n", "int (*)(void);\n", "int *;\n", "int g(void) { return 0; } ,\nint h(void) { return 1; }\n",
        "int g(void) { int , x; return 0; }\n", "int g(void) { int x, ; return 0; }\n", "int g(void) { int *; return 0; }\n",
    };
    ok = ok && c_direct_test_compile_mode(commas, obj_path, 1, NULL, NULL, gnu);
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(nameless) / sizeof(nameless[0])); i += 1)
    {
        ok = c_direct_test_compile_mode(nameless[i], obj_path, 1, NULL, NULL, gnu);
    }
    static const char named[] = "int a, b, *c, (*d)(void), e[2];\nint g(void) { int x = 1, y, *z = &x; y = *z; return a + b + y + e[0]; }\n";
    ok = ok && c_direct_test_compile_mode(named, obj_path, 0, NULL, NULL, gnu);
    static const char empty_argument[] = "#define F(x, ...) f(x, ## __VA_ARGS__)\nint f(int a, ...) { return a; }\nint g(void) { return F(1,); }\n";
    static const char left_out[] = "#define F(x, ...) f(x, ## __VA_ARGS__)\nint f(int a, ...) { return a; }\nint g(void) { return F(1); }\n";
    ok = ok && c_direct_test_compile_mode(empty_argument, obj_path, 1, NULL, NULL, gnu) && c_direct_test_compile_mode(left_out, obj_path, 0, NULL, NULL, gnu) &&
         c_direct_test_compile_mode(left_out, obj_path, 0, NULL, NULL, c17);
    static const char void_main[] = "void main(void) { }\n";
    static const char block_main[] = "int f(void) { void main(void); return 0; }\n";
    static const char long_main[] = "long main(void) { return 0; }\n";
    static const char int_main[] = "int main(void) { return 0; }\n";
    static const char typedef_main[] = "typedef void main(void);\nint g(void) { return 0; }\n";
    ok = ok && c_direct_test_compile_mode(void_main, obj_path, 1, NULL, NULL, c17) && c_direct_test_compile_mode(void_main, obj_path, 1, NULL, NULL, c23) &&
         c_direct_test_compile_mode(void_main, obj_path, 0, NULL, NULL, gnu) && c_direct_test_compile_mode(block_main, obj_path, 1, NULL, NULL, c17) &&
         c_direct_test_compile_mode(long_main, obj_path, 1, NULL, NULL, c17) && c_direct_test_compile_mode(int_main, obj_path, 0, NULL, NULL, c17) &&
         c_direct_test_compile_mode(typedef_main, obj_path, 0, NULL, NULL, c17);
    return ok;
}

// The driver's admission (#3592): `-c` of a unit by this executable in a child, without SOURCE_DATE_EPOCH and
// BUSTER_NO_DIRECT, which keep any unit off the direct path; 1 where the direct path wrote the object, 0 where the full
// pipeline did, -1 where neither did.
static int c_direct_test_driver_path(const char* source_path, const char* object_path, const char* const* options, uint32_t option_count)
{
    char executable[4096];
    const ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1u);
    int result = -1;
    if (length > 0)
    {
        executable[length] = '\0';
        const char* argv[16];
        uint32_t argc = 0;
        argv[argc++] = executable;
        argv[argc++] = "-c";
        for (uint32_t i = 0; i < option_count && argc < 12u; i += 1)
        {
            argv[argc++] = options[i];
        }
        argv[argc++] = source_path;
        argv[argc++] = "-o";
        argv[argc++] = object_path;
        argv[argc] = NULL;
        unlink(object_path);
        fflush(NULL);
        const pid_t child = fork();
        if (child == 0)
        {
            unsetenv("SOURCE_DATE_EPOCH");
            unsetenv("BUSTER_NO_DIRECT");
            const int null = open("/dev/null", O_WRONLY);
            if (null >= 0)
            {
                dup2(null, 1);
                dup2(null, 2);
            }
            execv(executable, (char* const*)argv);
            _exit(127);
        }
        int status = 0;
        const bool exited = child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        FILE* object = exited ? fopen(object_path, "rb") : NULL;
        if (object != NULL)
        {
            static char bytes[1u << 16];
            const size_t read = fread(bytes, 1, sizeof(bytes), object);
            fclose(object);
            result = memmem(bytes, read, "buster direct", 13) != NULL ? 1 : 0;
        }
        unlink(object_path);
    }
    return result;
}

static bool c_direct_test_admission(void)
{
    char plain[256];
    char trigraph[256];
    char keyword[256];
    char comma[256];
    char main_void[256];
    char raw[256];
    char object[256];
    snprintf(plain, sizeof(plain), "/tmp/buster_direct_admit_%d.c", (int)getpid());
    snprintf(trigraph, sizeof(trigraph), "/tmp/buster_direct_admit_tri_%d.c", (int)getpid());
    snprintf(keyword, sizeof(keyword), "/tmp/buster_direct_admit_asm_%d.c", (int)getpid());
    snprintf(comma, sizeof(comma), "/tmp/buster_direct_admit_comma_%d.c", (int)getpid());
    snprintf(main_void, sizeof(main_void), "/tmp/buster_direct_admit_main_%d.c", (int)getpid());
    snprintf(raw, sizeof(raw), "/tmp/buster_direct_admit_raw_%d.c", (int)getpid());
    snprintf(object, sizeof(object), "/tmp/buster_direct_admit_%d.o", (int)getpid());
    static const char plain_text[] = "int add(int a, int b) { return a + b; }\n";
    static const char trigraph_text[] = "/* ?" "?= */\nint add(int a, int b) { return a + b; }\n";
    static const char keyword_text[] = "int asm = 1;\nint get(void) { return asm; }\n";
    static const char comma_text[] = "#define G(...) f(0, ## __VA_ARGS__)\nint f(int a, ...) { return a; }\nint get(void) { return G(); }\n";
    static const char main_text[] = "void main(void) { }\n";
    static const char raw_text[] = "#if 0\nR\"(\n#endif\nint y;\n#if 0\n)\"\n#endif\nint x;\n";
    const char* const paths[6] = { plain, trigraph, keyword, comma, main_void, raw };
    const char* const texts[6] = { plain_text, trigraph_text, keyword_text, comma_text, main_text, raw_text };
    bool ok = true;
    for (uint32_t i = 0; ok && i < 6u; i += 1)
    {
        FILE* file = fopen(paths[i], "wb");
        ok = file != NULL && fputs(texts[i], file) >= 0;
        ok = file != NULL && fclose(file) == 0 && ok;
    }
    static const char* const c17[] = { "-std=c17" };
    static const char* const c99[] = { "-std=c99" };
    static const char* const c11_w[] = { "-std=c11", "-w" };
    static const char* const w[] = { "-w" };
    static const char* const w_twice[] = { "-w", "-w" };
    static const char* const w_wall[] = { "-w", "-Wall" };
    static const char* const gnu17[] = { "-std=gnu17" };
    static const char* const gnu17_trigraphs[] = { "-std=gnu17", "-trigraphs" };
    static const char* const gnu17_no_asm[] = { "-std=gnu17", "-fno-asm" };
    ok = ok && c_direct_test_driver_path(plain, object, c17, 1) == 1 && c_direct_test_driver_path(plain, object, c99, 1) == 1 &&
         c_direct_test_driver_path(plain, object, c11_w, 2) == 1 && c_direct_test_driver_path(plain, object, w, 1) == 1 &&
         c_direct_test_driver_path(plain, object, w_twice, 2) == 1 && c_direct_test_driver_path(plain, object, w_wall, 2) == 0;
    ok = ok && c_direct_test_driver_path(trigraph, object, c17, 1) == 0 && c_direct_test_driver_path(trigraph, object, gnu17, 1) == 1 &&
         c_direct_test_driver_path(trigraph, object, gnu17_trigraphs, 2) == 0;
    ok = ok && c_direct_test_driver_path(keyword, object, c17, 1) == 1 && c_direct_test_driver_path(keyword, object, gnu17_no_asm, 2) == 1 &&
         c_direct_test_driver_path(keyword, object, gnu17, 1) == -1;
    // G() is g(0) in GNU's modes and the error g(0,) in -std=c17's, as is a main that returns void.
    ok = ok && c_direct_test_driver_path(comma, object, gnu17, 1) == 1 && c_direct_test_driver_path(comma, object, c17, 1) == -1 &&
         c_direct_test_driver_path(main_void, object, gnu17, 1) == 1 && c_direct_test_driver_path(main_void, object, c17, 1) == -1;
    // A raw string literal in a skipped group (#3600): GNU's modes have them, so the full pipeline compiles the unit;
    // -std=c17's don't, so the direct path does.
    ok = ok && c_direct_test_driver_path(raw, object, gnu17, 1) == 0 && c_direct_test_driver_path(raw, object, c17, 1) == 1;
    for (uint32_t i = 0; i < 6u; i += 1)
    {
        unlink(paths[i]);
    }
    return ok;
}

static bool c_direct_test_classes(void)
{
    bool ok = true;
    for (uint32_t c = 0; c < 128u; c += 1)
    {
        const uint8_t kind = fast_ascii_to_kind[c];
        const bool space = c == ' ' || (c >= 9u && c <= 13u);
        const bool run = (fast_char_class[c] & 1u) != 0;
        const bool quote = c == '"' || c == '\'';
        // A '#' is one the lexer's rare branch pairs, and a backslash and every character with no token are
        // fast_lex_one's.
        const bool hard = c == '#' || c == '\\' || (kind == 0 && !space);
        const uint32_t expected = (space ? BUSTER_FCLASS_SPACE : 0u) | (quote ? BUSTER_FCLASS_QUOTE : 0u) | (hard ? BUSTER_FCLASS_HARD : 0u) |
                                  (run ? BUSTER_FCLASS_RUN : 0u) | (c == '.' ? BUSTER_FCLASS_DOT : 0u);
        ok = ok && fast_lex_class[c] == expected;
        // The class of the byte after another: a punctuator's second character, a run's, what makes a '.' a number's,
        // and what a run before it may be a prefix of or be spliced by.
        const uint32_t expected_next = fast_pair_second[c] | (run ? BUSTER_FCLASS_RUN : 0u) | (c == '.' || (c >= '0' && c <= '9') ? BUSTER_FCLASS_DOT : 0u) |
                                       (quote || c == '\\' ? BUSTER_FNEXT_AFTER : 0u);
        ok = ok && fast_lex_next_class[c] == expected_next && fast_pair_second[c] < 8u;
        // A run's character has an identifier's or a number's kind, a quote its literal's, and every other character
        // with a kind is a punctuator of one byte.
        ok = ok && run == (kind == FTOK_IDENT || kind == FTOK_INT_LIT) && quote == (kind == FTOK_STR_LIT || kind == FTOK_CHAR_LIT);
        ok = ok && (kind <= FTOK_STR_LIT || fast_punct_len[kind] == 1u);
        // A pair's kind by its two characters' classes is a punctuator of two bytes, the one fast_lex_one reads there.
        for (uint32_t d = 0; ok && d < 128u; d += 1)
        {
            const uint8_t pair = fast_pair_first[c] != 0 && fast_pair_second[d] != 0 ? fast_pair_kind[fast_pair_first[c] | fast_pair_second[d]] : 0u;
            const uint8_t text[4] = { (uint8_t)c, (uint8_t)d, ' ', ' ' };
            FastPP none = { 0 };
            FastTok tok = { 0 };
            uint32_t line = 1u;
            bool bol = false;
            const uint8_t* const end = pair != 0 ? fast_lex_one(&none, text, text + 3, &line, &bol, false, &tok) : text;
            ok = pair == 0 || (fast_punct_len[pair] == 2u && tok.kind == pair && end == text + 2);
        }
    }
    return ok;
}

// The window's numbers (fast_window_number): a decimal of one to eight digits with no leading zero, and "0x" with one
// to eight hexadecimal digits of either case, by their value and kind; anything else is the number lexer's.
static bool c_direct_test_window_numbers(void)
{
    static const struct { const char* text; bool taken; uint8_t kind; uint32_t value; } cases[] = {
        { "0", true, FTOK_INT_LIT, 0 }, { "7", true, FTOK_INT_LIT, 7 }, { "42", true, FTOK_INT_LIT, 42 }, { "12345678", true, FTOK_INT_LIT, 12345678 },
        { "99999999", true, FTOK_INT_LIT, 99999999 }, { "123456789", false, 0, 0 }, { "01", false, 0, 0 }, { "00", false, 0, 0 }, { "1u", false, 0, 0 },
        { "10L", false, 0, 0 }, { "1e5", false, 0, 0 }, { "0x1", true, FTOK_INT_LIT, 1 }, { "0X23", true, FTOK_INT_LIT, 0x23 }, { "0x456", true, FTOK_INT_LIT, 0x456 },
        { "0X789A", true, FTOK_INT_LIT, 0x789a }, { "0xbCdeF", true, FTOK_INT_LIT, 0xbcdef }, { "0x123456", true, FTOK_INT_LIT, 0x123456 },
        { "0x7654321", true, FTOK_INT_LIT, 0x7654321 }, { "0x7fffffff", true, FTOK_INT_LIT, 0x7fffffff }, { "0x80000000", true, FTOK_INT_U32, 0x80000000u },
        { "0xFFFFFFFF", true, FTOK_INT_U32, 0xffffffffu }, { "0x123456789", false, 0, 0 }, { "0x", false, 0, 0 }, { "0xg", false, 0, 0 }, { "0x1u", false, 0, 0 },
        { "0b101", false, 0, 0 }, { "0x1p3", false, 0, 0 }, { "1a", false, 0, 0 }, { "0xAbCdEf01", true, FTOK_INT_U32, 0xabcdef01u },
    };
    bool ok = true;
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        // The number, then bytes that are no part of it, sixteen readable from its first.
        char text[32];
        const uint32_t length = (uint32_t)strlen(cases[i].text);
        memset(text, ';', sizeof(text));
        memcpy(text, cases[i].text, length);
        uint8_t kind = 0;
        uint32_t value = 0;
        const bool taken = fast_window_number((const uint8_t*)text, length, &kind, &value);
        ok = taken == cases[i].taken && (!taken || (kind == cases[i].kind && value == cases[i].value));
        if (!ok)
        {
            fprintf(stderr, "test-direct: lexer: the window's number %s\n", cases[i].text);
        }
    }
    return ok;
}

// Pass A's reading of a text (FastScan, #3703) as marks, a byte each: 'c' a comment's byte, 't' a literal's byte after
// its opening quote, '#' a directive line's first character, '.' any other byte. The scan takes `step` blocks a step
// from the text's first byte, and each step's words and directive lines are read as it leaves them, the blocks before
// them given up. What the scan found that leaves the direct path and its doubts go to *out_leave and *out_doubts.
static bool c_direct_test_scan_marks(const uint8_t* text, uint32_t size, uint32_t step, bool c23, uint8_t raw_strings, uint32_t start, char* marks,
                                     uint32_t* out_leave, uint32_t* out_doubts)
{
    // Two steps' pairs of words and the pair after them, in whole cache lines (aligned_alloc's sizes are its alignment's).
    const size_t masks_size = ((2u * (size_t)BUSTER_FSCAN_STEP_BLOCKS + 2u) * 2u * sizeof(uint64_t) + 63u) & ~(size_t)63u;
    uint64_t* const masks = (uint64_t*)aligned_alloc(64, masks_size);
    // (The list, and 64 words after it that no step may write: a step ends where the list has less than a block's
    // worth free.)
    enum { guard_words = 64 };
    uint32_t* const directives = (uint32_t*)malloc(((size_t)BUSTER_FSCAN_DIRECTIVES + guard_words) * sizeof(uint32_t));
    bool ok = masks != NULL && directives != NULL && step != 0 && step <= BUSTER_FSCAN_STEP_BLOCKS;
    if (ok)
    {
        for (uint32_t g = 0; g < guard_words; g += 1)
        {
            directives[BUSTER_FSCAN_DIRECTIVES + g] = UINT32_C(0xa5a5a5a5);
        }
        FastScan scan = { .masks = masks, .directives = directives, .step_blocks = step };
        uint32_t read = start >> 6;
        uint32_t doubts = 0;
        bool more = size != 0;
        fast_scan_start(&scan, start, true);
        while (ok && more)
        {
            const bool scanned = fast_scan_step(&scan, text, size, (uint64_t)read * 64u, raw_strings, c23);
            ok = scanned && scan.end_block > read && scan.first_block <= read && scan.directive_count <= BUSTER_FSCAN_DIRECTIVES;
            for (uint32_t g = 0; ok && g < guard_words; g += 1)
            {
                ok = directives[BUSTER_FSCAN_DIRECTIVES + g] == UINT32_C(0xa5a5a5a5);
            }
            for (uint32_t b = read; ok && b < scan.end_block; b += 1)
            {
                const uint64_t* const words = fast_scan_words(&scan, b);
                // A byte is a comment's or a literal's, never both, and the bytes past the text's end are neither.
                ok = (words[0] & words[1]) == 0;
                for (uint32_t bit = 0; bit < 64u; bit += 1)
                {
                    const uint64_t at = (uint64_t)b * 64u + bit;
                    const bool comment = ((words[0] >> bit) & 1u) != 0;
                    const bool tail = ((words[1] >> bit) & 1u) != 0;
                    if (at >= start && at < size) { marks[at] = comment ? 'c' : tail ? 't' : '.'; }
                    else { ok = ok && !comment && !tail; }
                }
            }
            for (uint32_t d = 0; ok && d < scan.directive_count; d += 1)
            {
                // The list is in the text's order, and holds the '#' of the blocks the scan still has words for.
                ok = scan.directives[d] < size && text[scan.directives[d]] == '#' && (d == 0 || scan.directives[d - 1u] < scan.directives[d]);
                if (ok && scan.directives[d] >= (uint64_t)read * 64u) { marks[scan.directives[d]] = '#'; }
            }
            // (The scan keeps the doubts of the blocks it has words for, as its list does.)
            for (uint32_t d = 0; ok && d < scan.doubt_count && d < BUSTER_FSCAN_DOUBTS; d += 1)
            {
                doubts += scan.doubts[d] >= (uint64_t)read * 64u ? 1u : 0u;
            }
            read = scan.end_block;
            more = !scan.ended;
        }
        ok = ok && (size == 0 || scan.ended) && (uint64_t)read * 64u >= size;
        *out_leave = scan.leave;
        *out_doubts = doubts;
    }
    free(directives);
    free(masks);
    return ok;
}

// Pass A (#3703): the frozen readings of texts that hold what it decides (comments, literals and their escapes and
// splices, the '#' that start directive lines, what leaves the direct path), each at every offset of a block and the
// one after it, with the scan in steps of one, two and three blocks and of its own size, so that every carry between
// blocks (an open comment or literal, an escape's backslash, a "/*" or a "*/" in two halves, a line's start) crosses a
// block's end and a step's. Each text ends its file, whose last block the kernel reads by its bytes alone, and is read
// again by a scan that starts at its first byte.
static bool c_direct_test_scan(void)
{
    static const struct
    {
        const char* text;
        const char* marks;
        bool c23;
        uint8_t raw_strings;
        uint8_t leave;
        uint8_t doubts;
    } cases[] = {
        // Literals: an escaped quote doesn't close one, and an empty one is its quote's tail.
        { "x = \"a\\\"b\" + 'c' + '\\'' - \"\" - '';",
          ".....ttttt....tt....ttt....t....t.", false, 0, 0, 0 },
        // Comments: a line comment ends before its newline.
        { "/* a */ b // c\nd /* e\nf */ g",
          "ccccccc...cccc...ccccccccc..", false, 0, 0, 0 },
        // A literal hides a comment's start, and a comment a quote.
        { "\"/*\" a '\"' b \"//\" c /* \" ' */ d // \" '\ne",
          ".ttt....tt....ttt...ccccccccc...cccccc..", false, 0, 0, 0 },
        // "/*/" opens a comment and doesn't close it.
        { "a /*/ b */ c /**/ d /***/ e /*//*/ f /",
          "..cccccccc...cccc...ccccc...cccccc....", false, 0, 0, 0 },
        // No comment.
        { "a / * b * / c / / d * e",
          ".......................", false, 0, 0, 0 },
        // Backslashes in pairs.
        { "'\\\\' \"\\\\\" '\\'' \"\\\\\\\"\" code \"x\\\\\"",
          ".ttt..ttt..ttt..ttttt.......tttt", false, 0, 0, 0 },
        // A line comment goes on past a backslash and a newline, or "\r\n".
        { "// c \\\nstill the comment\ncode // d \\\r\nmore\r\ncode",
          "cccccccccccccccccccccccc......ccccccccccccc.....", false, 0, 0, 0 },
        // ... and ends at a newline after a backslash and blanks, where the full pipeline's goes on: the direct path leaves.
        { "a // c \\ \nb // d \\\t \r\ne // f \\ g\nh",
          "..ccccccc...ccccccccc...cccccccc..", false, 0, 8, 0 },
        // A newline cuts a literal.
        { "\"cut\ncode \"x 'cut\ncode",
          ".ttt.......tttttt.....", false, 0, 0, 0 },
        // ... unless a line splice ends there, blanks before its newline or not.
        { "\"spliced \\\n string\" code \"another \\ \t\nline\" code \"crlf \\\r\nline\" x",
          ".tttttttttttttttttt.......ttttttttttttttttt.......ttttttttttttt..", false, 0, 0, 0 },
        // ... and a "//" in such a string is no line comment that a splice with blanks ends: nothing leaves.
        { "x = \"//b \\ \n\" y",
          ".....tttttttt..", false, 0, 0, 0 },
        // A directive's '#' is its line's first character, past blanks, comments and a splice.
        { "#define A 1\n  # if 0\nx # y ## z\n/* c */ #endif\n \\\n# x\ny \\\n# z\n",
          "#.............#.................ccccccc.#.........#...........", false, 0, 0, 0 },
        // ... nor is a '#' after a splice's "\r\n", in the block after the backslash's too.
        { "a \\\r\n# b\n#c",
          ".........#.", false, 0, 0, 0 },
        // ... and a '#' in a comment that a splice carries on is none.
        { "#\n#\n  #\n/* c */#\n// l \\\n#\n#",
          "#.#...#.ccccccc#.cccccccc.#", false, 0, 0, 0 },
        // ... nor one after a comment that started on another line's text.
        { "a \"b\" /* c\n#if\n*/ # d\n\"e\n#f",
          "...tt.ccccccccccc......t.#.", false, 0, 0, 0 },
        // A literal that a splice carries on hides the next line's comment start.
        { "#if 0\n\"\\ \n=/*\n#else\n#endif",
          "#......tttttt.#.....#.....", false, 0, 0, 0 },
        // A backslash in code escapes nothing: a line splice's, a stray one.
        { "a = b + \\\n  c; \"d\" \\\r\n 'e' f \\ g",
          "................tt......tt......", false, 0, 0, 0 },
        // ... nor the quote right after it, in its block or the next.
        { "x \\\"y z\" \\\\'w' \\\n\"v\" and_text_after_it_so_that_the_block_after_the_backslash_is_the_kernels_too ; and_more_of_it_past_another_block",
          "....tttt....tt....tt...............................................................................................................", false, 0, 0, 0 },
        // ... with the backslash its block's last byte and the quote the next one's first.
        { "a \\\"b c\" d and_text_after_it_with_no_newline_and_no_quote_for_two_blocks_more_so_that_the_block_after_the_backslash_is_the_kernels_and_nothing_ends_a_misread_string",
          "....tttt............................................................................................................................................................", false, 0, 0, 0 },
        // A universal character name's backslash in code leaves.
        { "a \\u00e9 b",
          "..........", false, 0, 1, 0 },
        // ... past a line splice too.
        { "a \\\nu00e9 b",
          "...........", false, 0, 0, 0 },
        // ... and none in a literal or a comment.
        { "\"\\u00e9\" /* \\u00e9 */ // \\U0001\nx",
          ".ttttttt.cccccccccccc.ccccccccc..", false, 0, 0, 0 },
        // A comment the file's end cuts leaves.
        { "a /* open",
          "..ccccccc", false, 0, 4, 0 },
        // A lone carriage return leaves (#3719): in code, after a newline, another '\r' or a backslash, as the text's
        // last byte, in a block comment, a line comment and a string. "\r\n" stays.
        { "a\rb",
          "...", false, 0, 16, 0 },
        { "a\n\rb \r\r\nc",
          ".........", false, 0, 16, 0 },
        { "x \\\ry",
          ".....", false, 0, 16, 0 },
        { "a\r",
          "..", false, 0, 16, 0 },
        { "/* a\rb */ c",
          "ccccccccc..", false, 0, 16, 0 },
        { "// x\r#define V 2\ny",
          "cccccccccccccccc..", false, 0, 16, 0 },
        { "\"a\rb\" c",
          ".tttt..", false, 0, 16, 0 },
        { "a\r\nb /* c\r\n */ // d\r\n\"e\r\n",
          ".....ccccccccc.ccccc..tt.", false, 0, 0, 0 },
        // Without raw string literals, R is a name before a string.
        { "x = R\"(raw)\" y",
          "......tttttt..", false, 0, 0, 0 },
        // With them, a raw string literal leaves.
        { "x = R\"(raw)\" y",
          "......tttttt..", false, 1, 2, 0 },
        // ... with a prefix too.
        { "x = u8R\"x(raw)x\" y LR\"(z)\"",
          "........tttttttt......tttt", false, 1, 2, 0 },
        // ... and a string that holds an R is none.
        { "x = \"R\" R y",
          ".....tt....", false, 1, 0, 0 },
        // C23: an apostrophe after a number's character with a comment after it on its line is a doubt.
        { "x = 1'000 /* c */;",
          "......tttttttttttt", true, 0, 0, 1 },
        // ... and none where nothing after it is hidden either way.
        { "x'\\\\'{ != #",
          "..ttt......", true, 0, 0, 0 },
        // ... after an exponent's sign.
        { "a = 0x1p-'3' // c",
          "..........tt.cccc", true, 0, 0, 1 },
        // ... the second of a line's, after a name.
        { "b = 'c' + d' /* e */ f",
          ".....tt.....tttttttttt", true, 0, 0, 1 },
        // ... with a universal character name after it.
        { "1'2 \\u00e9",
          "..tttttttt", true, 0, 0, 1 },
    };
    static const uint32_t steps[] = { 1, 2, 3, BUSTER_FSCAN_STEP_BLOCKS };
    enum { shifts = 131 };
    bool ok = true;
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        const uint32_t length = (uint32_t)strlen(cases[i].text);
        ok = strlen(cases[i].marks) == length;
        for (uint32_t shift = 0; ok && shift < shifts; shift += 1)
        {
            // The text after `shift` blanks, in a block of its own size: a read past its end is one past the block's.
            const uint32_t size = shift + length;
            uint8_t* const text = (uint8_t*)malloc(size);
            char* const marks = (char*)malloc(size);
            ok = text != NULL && marks != NULL;
            if (ok)
            {
                memset(text, ' ', shift);
                memcpy(text + shift, cases[i].text, length);
            }
            for (uint32_t s = 0; ok && s < sizeof(steps) / sizeof(steps[0]); s += 1)
            {
                uint32_t leave = 0;
                uint32_t doubts = 0;
                memset(marks, '?', size);
                ok = c_direct_test_scan_marks(text, size, steps[s], cases[i].c23, cases[i].raw_strings, 0, marks, &leave, &doubts) && leave == cases[i].leave &&
                     doubts == cases[i].doubts && memcmp(marks + shift, cases[i].marks, length) == 0;
                for (uint32_t b = 0; ok && b < shift; b += 1)
                {
                    ok = marks[b] == '.';
                }
                // ... and a scan that starts at the text's first byte, a line's start inside a block, reads it the same:
                // that block's bytes from there on are the kernel's too, and the bytes before them are not the scan's,
                // here a comment's start that nothing closes.
                if (ok)
                {
                    if (shift >= 2u)
                    {
                        text[0] = '/';
                        text[1] = '*';
                    }
                    memset(marks, '?', size);
                    ok = c_direct_test_scan_marks(text, size, steps[s], cases[i].c23, cases[i].raw_strings, shift, marks, &leave, &doubts) &&
                         leave == cases[i].leave && doubts == cases[i].doubts && memcmp(marks + shift, cases[i].marks, length) == 0;
                    if (!ok)
                    {
                        fprintf(stderr, "test-direct: scan: case %u from its first byte, after %u bytes\n", i, shift);
                    }
                    memset(text, ' ', shift);
                }
                // ... and one that starts at a later line of it, where the line before ends in code and no splice joins
                // them: the bytes, the comments and the directive lines from there on are the same.
                for (uint32_t o = 1; ok && o < length; o += 1)
                {
                    const char* const t = cases[i].text;
                    const bool spliced = o >= 2u && (t[o - 2u] == '\\' || (t[o - 2u] == '\r' && o >= 3u && t[o - 3u] == '\\'));
                    if (t[o - 1u] == '\n' && cases[i].marks[o - 1u] == '.' && !spliced)
                    {
                        memset(marks, '?', size);
                        ok = c_direct_test_scan_marks(text, size, steps[s], cases[i].c23, cases[i].raw_strings, shift + o, marks, &leave, &doubts) &&
                             memcmp(marks + shift + o, cases[i].marks + o, length - o) == 0;
                        if (!ok)
                        {
                            fprintf(stderr, "test-direct: scan: case %u from its byte %u, after %u blanks, %u blocks a step\n", i, o, shift, steps[s]);
                        }
                    }
                }
                if (!ok)
                {
                    fprintf(stderr, "test-direct: scan: case %u after %u blanks, %u blocks a step: %.*s for %s (leaves %u, doubts %u)\n", i, shift, steps[s],
                            (int)length, marks + shift, cases[i].marks, leave, doubts);
                }
            }
            free(marks);
            free(text);
        }
    }
    // A scan that starts at a quote right after an 'R' it does not read: with raw string literals, the quote is one's
    // candidate all the same, and the unit leaves.
    for (uint32_t shift = 0; ok && shift < shifts; shift += 1)
    {
        static const char raw[] = "R\"(raw)\" y";
        const uint32_t size = shift + (uint32_t)(sizeof(raw) - 1u);
        uint8_t* const text = (uint8_t*)malloc(size);
        char* const marks = (char*)malloc(size);
        ok = text != NULL && marks != NULL;
        if (ok)
        {
            memset(text, ' ', shift);
            memcpy(text + shift, raw, sizeof(raw) - 1u);
        }
        for (uint32_t with = 0; ok && with < 2u; with += 1)
        {
            uint32_t leave = 0;
            uint32_t doubts = 0;
            ok = c_direct_test_scan_marks(text, size, BUSTER_FSCAN_STEP_BLOCKS, false, (uint8_t)with, shift + 1u, marks, &leave, &doubts) &&
                 leave == (with != 0 ? BUSTER_FSCAN_LEAVE_RAW : 0u) && memcmp(marks + shift + 1u, ".tttttt..", 9) == 0;
            if (!ok)
            {
                fprintf(stderr, "test-direct: scan: a quote after an 'R' the scan starts past, after %u blanks, raw strings %u: leaves %u\n", shift, with, leave);
            }
        }
        free(marks);
        free(text);
    }
    return ok;
}

// The tokens of `text` with pass A taking `step` blocks a step (0: its own size), whose windows end where its steps do.
// (With a small unit's table, which a run's setup touches a few pages of: these tests make thousands of runs.)
static bool c_direct_test_step_tokens(const char* text, uint64_t length, uint32_t step, bool c23, uint8_t* kinds, uint32_t* data, uint32_t capacity,
                                      uint32_t* out_count)
{
    return c_direct_test_tokens_mode(text, length, kinds, data, capacity, out_count, true, (CDirectTestMode){ .c23 = c23, .scan_step = step });
}

// ... and with the data of names, strings and pooled numbers by their content (CDirectTestMode.by_content).
static bool c_direct_test_content_tokens(const char* text, uint64_t length, uint32_t step, uint8_t* kinds, uint32_t* data, uint32_t capacity, uint32_t* out_count)
{
    return c_direct_test_tokens_mode(text, length, kinds, data, capacity, out_count, true, (CDirectTestMode){ .scan_step = step, .by_content = true });
}

// The two passes together (#3703): texts whose tokens depend on where a window, a scan's step or the file's last
// bytes (fast_lex_one's) meet what pass A carries, each after 0 to 130 blanks, with the file's end right after it and
// with blanks after it (so that its tokens are the windows', or the windows' up to each of its bytes in turn), by
// steps of pass A's own size and of one, two and three blocks. A case's tokens are the same in every layout: `kinds`, and for a number token its value.
typedef struct CDirectPassCase CDirectPassCase;
struct CDirectPassCase
{
    const char* before;      // the lines before the blanks: directives
    const char* text;
    bool c23;
    bool leaves;             // the direct path leaves the text: no tokens are asked
    uint32_t count;
    uint8_t kinds[12];
    uint32_t values[12];     // a number's value, a '(''s mark (1: an identity macro's), else 0 and not compared
};

static bool c_direct_test_passes(void)
{
    static const CDirectPassCase cases[] = {
        // A line's number after a string's line splices, by the windows and by fast_lex_one alike (the file's last
        // bytes were one short for each splice).
        { "", "s = \"ab\\\ncd\\\nef\"; a = __LINE__;", false, false, 8,
          { FTOK_IDENT, FTOK_ASSIGN, FTOK_STR_LIT, FTOK_SEMI, FTOK_IDENT, FTOK_ASSIGN, FTOK_INT_LIT, FTOK_SEMI }, { 0, 0, 0, 0, 0, 0, 3 } },
        { "", "s = \"ab\\\r\ncd\" \"e\\\nf\"; a = __LINE__;", false, false, 9,
          { FTOK_IDENT, FTOK_ASSIGN, FTOK_STR_LIT, FTOK_STR_LIT, FTOK_SEMI, FTOK_IDENT, FTOK_ASSIGN, FTOK_INT_LIT, FTOK_SEMI }, { 0, 0, 0, 0, 0, 0, 0, 3 } },
        // ... and after a string a macro's call takes, whose arguments the window gives in bulk or a token at a time.
        { "#define SECOND(x, y) y\n", "a = SECOND(\"ab\\\ncd\", 7) + __LINE__;", false, false, 6,
          { FTOK_IDENT, FTOK_ASSIGN, FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_SEMI }, { 0, 0, 7, 0, 3 } },
        // An identity macro's '(' is the macro's (its data 1, #3577) wherever its name's window ends, and no other
        // '(' is: the one after it in the next window, the file's last bytes, a plain one before and after.
        { "#define ID(x) (x)\n", "a = (b) + ID(c == d) + (e);", false, false, 16,
          { FTOK_IDENT, FTOK_ASSIGN, FTOK_LPAREN, FTOK_IDENT, FTOK_RPAREN, FTOK_PLUS, FTOK_LPAREN, FTOK_IDENT, FTOK_EQ, FTOK_IDENT, FTOK_RPAREN, FTOK_PLUS },
          { 0, 0, 0, 0, 0, 0, 1 } },
        { "#define ID(x) (x)\n", "ID (a) ID\t(b)(c);", false, false, 10,
          { FTOK_LPAREN, FTOK_IDENT, FTOK_RPAREN, FTOK_LPAREN, FTOK_IDENT, FTOK_RPAREN, FTOK_LPAREN, FTOK_IDENT, FTOK_RPAREN, FTOK_SEMI },
          { 1, 0, 0, 1, 0, 0, 0 } },
        // A comment that the file's last bytes start in, or a window's or a step's end stands in: the tokens after it.
        { "", "a /* a comment of more bytes than the file's last ones, which fast_lex_one lexes: 0123456789 0123456789 0123456789 "
              "0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 */ b", false, false, 2, { FTOK_IDENT, FTOK_IDENT }, { 0 } },
        { "", "a // a line comment of more bytes than the file's last ones, which fast_lex_one lexes: 0123456789 0123456789 0123456789 "
              "0123456789 0123456789 0123456789 0123456789 0123456789 0123456789\nb", false, false, 2, { FTOK_IDENT, FTOK_IDENT }, { 0 } },
        { "", "a /* one */ /* comment *//* after */ // another\n/**//*/ and another: 0123456789 0123456789 0123456789 0123456789 0123456789 */ b", false,
          false, 2, { FTOK_IDENT, FTOK_IDENT }, { 0 } },
        // A skipped group's literal that a line splice carries on hides the comment's start on its next line: the
        // group ends at its own #endif or #else (the full pipeline's reading; a "\r\n" or blanks before the newline).
        { "", "#if 0\n\"\\\r\n)/*\n#endif\n=\n#if 0\n*/\n#endif\n", false, false, 1, { FTOK_ASSIGN }, { 0 } },
        { "", "#if 0\n\"\\ \n=/*\n#else\ne\n#endif\n", false, false, 1, { FTOK_IDENT }, { 0 } },
        { "", "#if 0\n'\\\n/*'\n#else\ne\n#endif /* */\n", false, false, 1, { FTOK_IDENT }, { 0 } },
        // C23: an apostrophe after a name's character in a skipped group, with nothing after it that one reading
        // hides and the other shows, stays; with a comment's start after it, it leaves.
        { "", "#if 0\nx'\\\\'{ != #\ny'z' \"/\" '*'\n#endif\n;", true, false, 1, { FTOK_SEMI }, { 0 } },
        { "", "#if 0\n1'000 /* '\n#endif\n;", true, true, 0, { 0 }, { 0 } },
        { "", "#if 0\n1'000 /* '\n#endif\n;", false, false, 1, { FTOK_SEMI }, { 0 } },
        // A line comment that a backslash and blanks before its newline carry on by the full pipeline's reading (it
        // warns of them) leaves, by the scan and by fast_lex_one: the next line is the comment's there.
        { "", "a // c \\ \n == b\n", false, true, 0, { 0 }, { 0 } },
        { "", "a // c \\\t\r\n == b\n", false, true, 0, { 0 }, { 0 } },
        { "", "a // c \\\n == b\nc // d \\ e\n", false, false, 2, { FTOK_IDENT, FTOK_IDENT }, { 0 } },
        { "", "#if 1\na\n#endif // c \\ \n == b\n", false, true, 0, { 0 }, { 0 } },
        // A '#' in a line is a token, and a null directive is none.
        { "", "a # b ## c\n#\n # /* null */\nd", false, false, 6, { FTOK_IDENT, FTOK_HASH, FTOK_IDENT, FTOK_HASHHASH, FTOK_IDENT, FTOK_IDENT }, { 0 } },
        // A literal's prefix at a block's last byte, its quote the next block's first or the first of the file's last
        // bytes: one token (the windows' last block before those bytes gave a name and a plain string).
        { "", "s = u8\"abcdefghijklmn\";", false, false, 4, { FTOK_IDENT, FTOK_ASSIGN, FTOK_STR_LIT, FTOK_SEMI }, { 0 } },
        // A lone carriage return, a '\r' with no '\n' after it, ends a line for the full pipeline (it counts it, and a
        // line comment ends there) and leaves wherever it stands (#3719): in code, after a newline or another '\r',
        // after a backslash, in a comment, a literal or a skipped group, as the file's last byte; and in a literal
        // longer than a scan's step, whose bytes fast_lex_one reads past the scan's end. "\r\n" is one newline.
        { "", "a\rb = __LINE__;", false, true, 0, { 0 }, { 0 } },
        { "", "a\n\rb \r\r\nc", false, true, 0, { 0 }, { 0 } },
        { "", "a = b \\\r+ c;", false, true, 0, { 0 }, { 0 } },
        { "", "a // c\rb\n", false, true, 0, { 0 }, { 0 } },
        { "", "a /* c\r */ b", false, true, 0, { 0 }, { 0 } },
        { "", "s = \"a\rb\";", false, true, 0, { 0 }, { 0 } },
        { "", "#if 0\nx\ry\n#endif\n;", false, true, 0, { 0 }, { 0 } },
        { "", "a = b;\r", false, true, 0, { 0 }, { 0 } },
        { "", "s = \"\r0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 \"; t = \"0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 0123456789 \r\";", false, true, 0, { 0 }, { 0 } },
        { "", "a\r\nb /* c\r\n */ = \"d\\\r\ne\"; // f\r\n__LINE__", false, false, 6,
          { FTOK_IDENT, FTOK_IDENT, FTOK_ASSIGN, FTOK_STR_LIT, FTOK_SEMI, FTOK_INT_LIT }, { 0, 0, 0, 0, 0, 5 } },
    };
    enum { capacity = 64, shifts = 131, text_size = 1024 };
    static const uint32_t steps[] = { 0, 1, 2, 3 };
    uint8_t kinds[capacity];
    uint32_t data[capacity];
    char text[text_size];
    bool ok = true;
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        const CDirectPassCase* const c = cases + i;
        const uint32_t before_length = (uint32_t)strlen(c->before);
        const uint32_t case_length = (uint32_t)strlen(c->text);
        for (uint32_t layout = 0; ok && layout < 3u * shifts; layout += 1)
        {
            // The file ends right after the text (its last tokens are fast_lex_one's), 200 blanks after it (all of
            // them are a window's), or 100 (the windows' last block ends in the text, at each of its bytes in turn).
            const uint32_t shift = layout % shifts;
            const uint32_t padding = layout / shifts * 100u;
            uint32_t length = before_length;
            memcpy(text, c->before, before_length);
            memset(text + length, ' ', shift);
            length += shift;
            memcpy(text + length, c->text, case_length);
            length += case_length;
            // (No newline before the blanks: a text that ends in a directive's line keeps its line.)
            memset(text + length, ' ', padding);
            length += padding;
            ok = length <= text_size;
            for (uint32_t s = 0; ok && s < sizeof(steps) / sizeof(steps[0]); s += 1)
            {
                uint32_t count = 0;
                const bool taken = c_direct_test_step_tokens(text, length, steps[s], c->c23, kinds, data, capacity, &count);
                ok = taken == !c->leaves && (c->leaves || count == c->count);
                for (uint32_t t = 0; ok && !c->leaves && t < count && t < 12u; t += 1)
                {
                    const bool valued = kinds[t] == FTOK_INT_LIT || kinds[t] == FTOK_LPAREN;
                    ok = kinds[t] == c->kinds[t] && (!valued || data[t] == c->values[t]);
                }
                if (!ok)
                {
                    fprintf(stderr, "test-direct: passes: case %u after %u blanks and before %u, %u blocks a step: %u tokens%s\n", i, shift, padding, steps[s], count,
                            taken ? "" : ", left");
                }
            }
        }
    }

    // More directive lines in a step's blocks than the scan's list holds, in text and in a skipped group: the scan
    // stops its step where the list is full, and the lines go on in the next.
    if (ok)
    {
        enum { lines = 3 * BUSTER_FSCAN_DIRECTIVES, long_size = 2 * lines + 256 };
        char* const many = (char*)malloc(long_size);
        ok = many != NULL;
        for (uint32_t skipped = 0; ok && skipped < 2u; skipped += 1)
        {
            uint32_t length = 0;
            if (skipped != 0) { memcpy(many, "#if 0\n", 6); length = 6u; }
            for (uint32_t i = 0; i < lines; i += 1)
            {
                many[length++] = '#';
                many[length++] = '\n';
            }
            if (skipped != 0) { memcpy(many + length, "#endif\n", 7); length += 7u; }
            static const char last[] = "a = __LINE__;";
            memcpy(many + length, last, sizeof(last) - 1u);
            length += sizeof(last) - 1u;
            memset(many + length, ' ', 200);
            length += 200u;
            for (uint32_t s = 0; ok && s < sizeof(steps) / sizeof(steps[0]); s += 1)
            {
                uint32_t count = 0;
                ok = c_direct_test_step_tokens(many, length, steps[s], false, kinds, data, capacity, &count) && count == 4u && kinds[0] == FTOK_IDENT &&
                     kinds[2] == FTOK_INT_LIT && data[2] == lines + 1u + 2u * skipped;
                if (!ok)
                {
                    fprintf(stderr, "test-direct: passes: %u directive lines%s, %u blocks a step\n", (uint32_t)lines, skipped != 0 ? " in a skipped group" : "", steps[s]);
                }
            }
        }
        free(many);
    }

    // A skipped group longer than the scan's buffer, with comments, literals and directives in it: its lines are
    // counted as the scan's steps pass them, and the text after it has its line.
    if (ok)
    {
        enum { groups = 600, long_size = groups * 160 + 512 };
        char* const group = (char*)malloc(long_size);
        ok = group != NULL;
        if (ok)
        {
            uint32_t length = (uint32_t)snprintf(group, long_size, "#if 0\n");
            for (uint32_t i = 0; i < groups; i += 1)
            {
                length += (uint32_t)snprintf(group + length, long_size - length,
                                             "text %u /* a comment\n#endif in it */ \"a literal with #endif\"\n# if 1\n  it's text // #endif\n#else\n#endif\n", i);
            }
            length += (uint32_t)snprintf(group + length, long_size - length, "#else\na = __LINE__;\n#endif\n%100s\n", "");
            for (uint32_t s = 0; ok && s < sizeof(steps) / sizeof(steps[0]); s += 1)
            {
                uint32_t count = 0;
                ok = c_direct_test_step_tokens(group, length, steps[s], false, kinds, data, capacity, &count) && count == 4u && kinds[2] == FTOK_INT_LIT &&
                     data[2] == 6u * groups + 3u;
                if (!ok)
                {
                    fprintf(stderr, "test-direct: passes: a long skipped group, %u blocks a step (%u tokens, line %u)\n", steps[s], count, count > 2u ? data[2] : 0u);
                }
            }
        }
        free(group);
    }

    // An identifier longer than a window's span and than its entry's length holds: the direct path leaves it, by every
    // step (the window gives it up to fast_lex_one, and the table refuses it).
    if (ok)
    {
        enum { long_size = 70000 + 512 };
        char* const name = (char*)malloc(long_size);
        ok = name != NULL;
        if (ok)
        {
            memcpy(name, "a = ", 4);
            memset(name + 4, 'x', 70000);
            memcpy(name + 70004, ";\n", 2);
            memset(name + 70006, ' ', 200);
            for (uint32_t s = 0; ok && s < sizeof(steps) / sizeof(steps[0]); s += 1)
            {
                uint32_t count = 0;
                ok = !c_direct_test_step_tokens(name, 70206u, steps[s], false, kinds, data, capacity, &count);
                if (!ok)
                {
                    fprintf(stderr, "test-direct: passes: an identifier of 70,000 bytes was taken, %u blocks a step\n", steps[s]);
                }
            }
        }
        free(name);
    }
    return ok;
}

// Directive lines read where they stand (#3703): a directive's name and the name it takes from the text's bytes, a
// definition of nothing or of one plain token from its bytes, and any other definition the reader can't refuse left
// unread until the macro is used. Each case is a text with its directive lines after 0 to 66 blanks, so that each line
// meets every offset of a block, with the file's end right after it (its lines are then fast_lex_one's and the token
// reader's: the same tokens), 100 blanks later or 200 (the lines are read from their bytes), by the scan's own step and
// by steps of one block. The tokens are a case's `kinds`, a number token's value and a '(''s mark.
static bool c_direct_test_directive_lines(void)
{
    static const CDirectPassCase cases[] = {
        // #ifdef, #ifndef, #else, #endif and #undef, with blanks and comments about them.
        { "", "#define A 1\n#ifdef A\n11\n#else\n12\n#endif\n#ifndef A\n13\n#else\n14\n#endif\n#undef A\n#ifdef A\n15\n#else\n16\n#endif", false, false, 3,
          { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT }, { 11, 14, 16 } },
        { "", "#\tdefine  A\t2\n# ifdef\tA /* c */\n21\n#  endif // c\n#ifndef B /* c\n c */ \n22\n#endif\n", false, false, 2, { FTOK_INT_LIT, FTOK_INT_LIT }, { 21, 22 } },
        // A name of sixteen bytes, of more, one that differs in its last byte, and a keyword's.
        { "", "#define a_name_sixteen_b 3\n#ifdef a_name_sixteen_b\n31\n#endif\n#define a_name_of_more_than_sixteen_bytes 4\n"
              "#ifdef a_name_of_more_than_sixteen_bytes\n32\n#endif\n#ifdef a_name_of_more_than_sixteen_byte\n33\n#endif\n#ifdef int\n34\n#endif\n", false, false, 2,
          { FTOK_INT_LIT, FTOK_INT_LIT }, { 31, 32 } },
        // A comment before the name a directive takes, right after it, or before the directive's own name: the reader's.
        { "", "#define A 1\n#ifdef /**/ A\n41\n#endif\n#ifdef A/**/\n42\n#endif\n#/**/ifdef A\n43\n#endif\n#ifndef/**/A\n#else\n44\n#endif\n", false, false, 4,
          { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT }, { 41, 42, 43, 44 } },
        // Blank lines and comments between two directives hold no token, and their lines count.
        { "", "#define A 5\n\n/* a comment\n   of lines */\n\n  // another\n#ifdef A\na = __LINE__;\n#endif\n", false, false, 4,
          { FTOK_IDENT, FTOK_ASSIGN, FTOK_INT_LIT, FTOK_SEMI }, { 0, 0, 8 } },
        { "", "#\n# /* null */\n#define A 6\nA", false, false, 1, { FTOK_INT_LIT }, { 6 } },
        // What the full pipeline diagnoses leaves, by the bytes and by the reader alike.
        { "", "#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 1\n#endif A\n", false, true, 0, { 0 }, { 0 } },
        { "", "#ifdef\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#ifdef 1\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#ifdef A B\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#ifdef L\"x\"\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#ifdef FO\\\nO\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define\\\n A 1\n", false, true, 0, { 0 }, { 0 } },
        { "", "#undef __LINE__\n", false, true, 0, { 0 }, { 0 } },
        { "", "#unknown\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define defined 1\n", false, true, 0, { 0 }, { 0 } },
        // A definition of one plain token: a number, a name, a keyword, a string; of nothing; with comments after.
        { "", "#define N 42\n#define H 0x1F\n#define Z 0\n#define W      77   /* seventy-seven */\n#define T\t8\t// eight\nN H Z W T", false, false, 5,
          { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT }, { 42, 31, 0, 77, 8 } },
        { "", "#define A b\n#define I int\n#define S \"text\"\n#define E\n#define E2 /* nothing */\n#define E3 // nothing\nA I S E E2 E3 ;", false, false, 4,
          { FTOK_IDENT, FTOK_KW_INT, FTOK_STR_LIT, FTOK_SEMI }, { 0 } },
        // A one-token macro whose token is a name follows the name's meaning where it is used.
        { "", "#define A B\n#define B 3\nA\n#undef B\nA\n#define B C\n#define C 4\nA", false, false, 3, { FTOK_INT_LIT, FTOK_IDENT, FTOK_INT_LIT }, { 3, 0, 4 } },
        { "", "#define N 7\r\n#define E\r\n#ifdef N\r\nN E\r\n#endif\r\n", false, false, 1, { FTOK_INT_LIT }, { 7 } },
        { "", "#define N 9 /* a\n b\n c */\na = __LINE__ + N;", false, false, 6, { FTOK_IDENT, FTOK_ASSIGN, FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_SEMI },
          { 0, 0, 4, 0, 9 } },
        { "", "#define A 1\n#define B 2\n#define C 3\n#define D 4\na = __LINE__ + A + B + C + D;", false, false, 12,
          { FTOK_IDENT, FTOK_ASSIGN, FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_SEMI },
          { 0, 0, 5, 0, 1, 0, 2, 0, 3, 0, 4 } },
        // A macro defined again with the same text stays, and with another leaves.
        { "", "#define N 5\n#define N 5\n#define  N  5 /* c */\nN", false, false, 1, { FTOK_INT_LIT }, { 5 } },
        { "", "#define N 5\n#define N 6\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define F(x) (x + 1)\n#define F(x) (x + 1)\n#define F( x ) (x + 1) // c\nF(2)", false, false, 5,
          { FTOK_LPAREN, FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_RPAREN }, { 1, 2, 0, 1 } },
        { "", "#define F(x) (x + 1)\n#define F(y) (y + 1)\n", false, true, 0, { 0 }, { 0 } },
        // A token the direct path leaves at where it is defined leaves, whether the macro is used or not.
        { "", "#define X __VA_OPT__\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define X 08\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define X 0x1G\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define X 12ab\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define X \"abc\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define X 1'000\n", false, true, 0, { 0 }, { 0 } },
        // A number the full pipeline diagnoses where it is used: a macro may hold one.
        { "", "#define X 0x\nint a;", false, false, 3, { FTOK_KW_INT, FTOK_IDENT, FTOK_SEMI }, { 0 } },
        { "", "#define X 0x\nX", false, true, 0, { 0 }, { 0 } },
        // A definition left unread and read at its first use: an object-like macro's tokens, a function-like macro's
        // call, an identity macro's '(' (its mark), nested macros, a macro in #if, a body's comment of several lines.
        { "", "#define X (1 + 2)\n#define Y  X * 3  /* c */\nY", false, false, 7,
          { FTOK_LPAREN, FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_RPAREN, FTOK_STAR, FTOK_INT_LIT }, { 1, 1, 0, 2, 0, 0, 3 } },
        { "", "#define F(a, b) ((a) < (b) ? (a) : (b))\nF(1, 2)", false, false, 17,
          { FTOK_LPAREN, FTOK_LPAREN, FTOK_INT_LIT, FTOK_RPAREN, FTOK_LT, FTOK_LPAREN, FTOK_INT_LIT, FTOK_RPAREN, FTOK_QUESTION, FTOK_LPAREN, FTOK_INT_LIT, FTOK_RPAREN },
          { 1, 1, 1, 0, 0, 1, 2, 0, 0, 1, 1 } },
        { "", "#define ID(x) (x)\nID(c) + ID (7)", false, false, 7, { FTOK_LPAREN, FTOK_IDENT, FTOK_RPAREN, FTOK_PLUS, FTOK_LPAREN, FTOK_INT_LIT, FTOK_RPAREN },
          { 1, 0, 0, 0, 1, 7 } },
        { "", "#define A (B + 1)\n#define B (C)\n#define C 3\nA", false, false, 7,
          { FTOK_LPAREN, FTOK_LPAREN, FTOK_INT_LIT, FTOK_RPAREN, FTOK_PLUS, FTOK_INT_LIT, FTOK_RPAREN }, { 1, 1, 3, 0, 0, 1 } },
        { "", "#define A (1 + 1)\n#define G(x) ((x) * 2)\n#if A == 2 && G(3) == 6\n51\n#else\n52\n#endif", false, false, 1, { FTOK_INT_LIT }, { 51 } },
        { "", "#define X (1 /* a\n b */ + 2)\na = __LINE__ + X;", false, false, 10,
          { FTOK_IDENT, FTOK_ASSIGN, FTOK_INT_LIT, FTOK_PLUS, FTOK_LPAREN, FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_RPAREN, FTOK_SEMI }, { 0, 0, 3, 0, 1, 1, 0, 2 } },
        { "", "#define F( a , b )a+b\n#define G() 5\n#define H(x)\nF(1,2) G() H(3) 6", false, false, 5,
          { FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT }, { 1, 0, 2, 5, 6 } },
        { "", "#define F(x) x\nint F;", false, false, 3, { FTOK_KW_INT, FTOK_IDENT, FTOK_SEMI }, { 0 } },
        { "", "#define TWO 2\n#define ADD(a, b) ((a) + (b))\n#define SQ(x) ((x) * (x))\nADD(SQ(TWO), TWO)", false, false, 17,
          { FTOK_LPAREN, FTOK_LPAREN, FTOK_LPAREN, FTOK_LPAREN, FTOK_INT_LIT, FTOK_RPAREN, FTOK_STAR, FTOK_LPAREN, FTOK_INT_LIT, FTOK_RPAREN, FTOK_RPAREN, FTOK_RPAREN },
          { 1, 1, 1, 1, 2, 0, 0, 1, 2 } },
        // Numbers in the forms that stay unread, strings, and a reader's body (a variadic macro's, an exponent).
        { "", "#define X (1UL + 0xFFu + 0 + 10)\nX", false, false, 9,
          { FTOK_LPAREN, FTOK_INT_U64, FTOK_PLUS, FTOK_INT_U32, FTOK_PLUS, FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_RPAREN }, { 1, 0, 0, 0, 0, 0, 0, 10 } },
        { "", "#define M \"a\" \"b\"\n#define P(x) x \"s\"\nM P(1)", false, false, 4, { FTOK_STR_LIT, FTOK_STR_LIT, FTOK_INT_LIT, FTOK_STR_LIT }, { 0, 0, 1 } },
        { "", "#define V(...) __VA_ARGS__\n#define W(a, ...) a + __VA_ARGS__\nV(1, 2) W(3, 4)", false, false, 6,
          { FTOK_INT_LIT, FTOK_COMMA, FTOK_INT_LIT, FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT }, { 1, 0, 2, 3, 0, 4 } },
        { "", "#define X (1e3 + 'c')\nX", false, false, 5, { FTOK_LPAREN, FTOK_FLOAT_LIT, FTOK_PLUS, FTOK_CHAR_LIT, FTOK_RPAREN }, { 1 } },
        // What the full pipeline diagnoses in a definition leaves where the macro is defined, used or not.
        { "", "#define BAD(x) #y\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define F(a, a) a\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define F(a b) a\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define F(a,) a\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define F(,a) a\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define F(1) x\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define F(a x\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define F(x) __VA_OPT__(x)\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define X 08 + 1\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define X 0x1G + 1\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define X (\"abc)\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define X ## y\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define X y ##\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define X+1\n", false, true, 0, { 0 }, { 0 } },
        // "##" between two names or numbers may wait; any other '#' is the reader's, where the macro is defined.
        { "", "#define CAT(a, b) a ## b\n#define J x##y\n#define K 1 ## 2\nCAT(p, q) J K CAT(3,4)", false, false, 4,
          { FTOK_IDENT, FTOK_IDENT, FTOK_INT_LIT, FTOK_INT_LIT }, { 0, 0, 12, 34 } },
        { "", "#define S(x) #x\n#define T(x) S(x) ## _t\nS(a)", false, false, 1, { FTOK_STR_LIT }, { 0 } },
        { "", "#define X a ### b\nint a;", false, false, 3, { FTOK_KW_INT, FTOK_IDENT, FTOK_SEMI }, { 0 } },
        { "", "#define F(x) x # y\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define F(x) ( ## x)\nint a;", false, false, 3, { FTOK_KW_INT, FTOK_IDENT, FTOK_SEMI }, { 0 } },
        // A comment after a definition's text: the line's last thing, one more text follows, one a splice carries on,
        // two of them, one right after the name, one a string holds, and one the file ends in.
        { "", "#define A/* c */1\n#define B 2 /* c */ + 1\n#define C 3 // c \\\n + 1\nA B C", false, false, 5,
          { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_INT_LIT }, { 1, 2, 0, 1, 3 } },
        { "", "#define D 4 /*/ still it */\n#define E 5 /* a */ /* b */\n#define G \"//\" /* c */\n#define I 8 //\nD E G I", false, false, 4,
          { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_STR_LIT, FTOK_INT_LIT }, { 4, 5, 0, 8 } },
        { "", "#define H(x) x /* c */\n#define J/**/\n#define K /* c */\n#define L(x) /* c */ x // d\nH(7) J K L(9) k", false, false, 3,
          { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_IDENT }, { 7, 9, 0 } },
        { "", "#define M 1 /* a comment\n of two lines */ + 2\n#define N 3 /* one that ends its line */\t \nM N", false, false, 4,
          { FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_INT_LIT }, { 1, 0, 2, 3 } },
        { "", "#define F 6 /* the file ends in it\nF", false, true, 0, { 0 }, { 0 } },
        // A '#' the reader stands on in a line, after a macro's call or its name, starts no directive.
        { "", "#define M() 1\n#define K (2)\nM()#\nK#define Z 3\nZ", false, false, 10,
          { FTOK_INT_LIT, FTOK_HASH, FTOK_LPAREN, FTOK_INT_LIT, FTOK_RPAREN, FTOK_HASH, FTOK_IDENT, FTOK_IDENT, FTOK_INT_LIT, FTOK_IDENT }, { 1, 0, 1, 2, 0, 0, 0, 0, 3 } },
        // A condition read from its line's bytes: `defined`, names, integers, operators, a comment.
        { "", "#define A 1\n#define Z 0\n#if defined(A) && !defined(B)\n61\n#endif\n#if defined A && defined ( Z ) && !defined B\n62\n#endif\n"
              "#if defined(B) || defined(C)\n63\n#elif defined(A)\n64\n#else\n65\n#endif\n", false, false, 3, { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT }, { 61, 62, 64 } },
        { "", "#define A 1\n#define Z 0\n#if A\n71\n#endif\n#if Z\n72\n#endif\n#if U\n73\n#endif\n#if !U && A && !Z\n74\n#endif\n#if (A + 2) * 3 == 9 && 7 / 2 == 3 && 7 % 4 == 3\n75\n#endif\n",
          false, false, 3, { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT }, { 71, 74, 75 } },
        { "", "#if 1 << 4 == 16 && 256 >> 4 == 16 && (5 & 3) == 1 && (5 | 3) == 7 && (5 ^ 3) == 6 && ~0 == -1\n81\n#endif\n#if 1 < 2 && 2 <= 2 && 3 > 2 && 3 >= 3 && 1 != 2\n82\n#endif\n"
              "#if 0 ? 1 : 2\n83\n#endif\n#if (1, 0)\n84\n#endif\n#if 0x10 == 16 && 010 == 8 && 10UL == 10 && -1 < 0 && +1 > 0\n85\n#endif\n", false, false, 4,
          { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT }, { 81, 82, 83, 85 } },
        { "", "#define A 1\n#if defined(A) /* a comment */ && A // another\n91\n#endif\n#if/**/A/**/==/**/1\n92\n#endif\n#if A /* a comment\n of two lines */ == 1\n93\n#endif\n", false,
          false, 3, { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT }, { 91, 92, 93 } },
        { "", "#define A (1)\n#define F(x) x\n#define N -1\n#if A == 1 && F(2) == 2 && N < 0 && 'a' == 97\n101\n#endif\n#if defined(A) \\\n && A\n102\n#endif\n", false, false, 2,
          { FTOK_INT_LIT, FTOK_INT_LIT }, { 101, 102 } },
        { "", "#define A 1\n#define B A\n#define C B\n#if C == 1\n111\n#endif\n#if true\n112\n#endif\n#if 18446744073709551615U > 4294967296 && 4294967296 > 0\n113\n#endif\n",
          false, false, 2, { FTOK_INT_LIT, FTOK_INT_LIT }, { 111, 113 } },
        { "", "#if true\n121\n#endif\n", true, false, 1, { FTOK_INT_LIT }, { 121 } },
        // A condition over several lines: a splice that a blank keeps from joining two tokens is passed, and the lines
        // count (one with no blank about it is the reader's, which may join what stands on its two sides).
        { "", "#define A 1\n#if defined(A) && \\\n    !defined(B) \\\n && A\n151\n#endif\n#if defined(A) &&\\\n A \\\n== 1\na = __LINE__;\n#endif\n",
          false, false, 5, { FTOK_INT_LIT, FTOK_IDENT, FTOK_ASSIGN, FTOK_INT_LIT, FTOK_SEMI }, { 151, 0, 0, 10 } },
        { "", "#if 1 \\\r\n + 1 == 2\r\n161\r\n#endif\r\n", false, false, 1, { FTOK_INT_LIT }, { 161 } },
        // A one-character operator twice is two tokens: parentheses, '!', '~'; "--" is one, which no condition has.
        { "", "#define A 1\n#if ((defined(A)) && (!!A)) && !!A && ~~1 == 1 && - -1 == 1 && !(!!0)\n141\n#endif\n#if ((1))\n142\n#endif\n", false, false, 2,
          { FTOK_INT_LIT, FTOK_INT_LIT }, { 141, 142 } },
        { "", "#if 2 --1\n#endif\n", false, true, 0, { 0 }, { 0 } },
        // What the line's reader decides: a name that only starts as `defined` does, a builtin's, a macro of more
        // tokens than one, a function-like macro's call, a line comment that a splice carries on.
        { "", "#define defines 1\n#define N 1 + 1\n#define G() 3\n#if defines == 1\n131\n#endif\n#if N == 2\n132\n#endif\n#if G() == 3\n133\n#endif\n#if __LINE__\n134\n#endif\n"
              "#if 1 // c \\\n + 1\n135\n#endif\n", false, false, 5, { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT }, { 131, 132, 133, 134, 135 } },
        // What the full pipeline diagnoses in a condition leaves.
        { "", "#define defines 1\n#define ZERO 0\n#if defines ZERO\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#define A 1\n#if defined(A x\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 1.0 + 1\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 4 /\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 1 &&\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if !\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 1 0\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 1 +\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if (1\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 1)\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 1 2\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if defined\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if defined(\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if defined(A\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if defined(1)\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 1 = 1\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 1 ++ 1\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 1.0\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 08\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 1 / 0\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if \"a\"\n#endif\n", false, true, 0, { 0 }, { 0 } },
        { "", "#if 1 /* a comment the file ends in\n", false, true, 0, { 0 }, { 0 } },
    };
    enum { capacity = 64, shifts = 67, text_size = 1024 };
    static const uint32_t steps[] = { 0, 1 };
    uint8_t kinds[capacity];
    uint32_t data[capacity];
    char text[text_size];
    bool ok = true;
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        const CDirectPassCase* const c = cases + i;
        const uint32_t case_length = (uint32_t)strlen(c->text);
        for (uint32_t layout = 0; ok && layout < 3u * shifts; layout += 1)
        {
            const uint32_t shift = layout % shifts;
            const uint32_t padding = layout / shifts * 100u;
            uint32_t length = shift;
            memset(text, ' ', shift);
            memcpy(text + length, c->text, case_length);
            length += case_length;
            memset(text + length, ' ', padding);
            length += padding;
            ok = length <= text_size;
            // (By both readings of a definition: a file's before the main one, which waits where it can, and the main
            // file's, read where it stands.)
            for (uint32_t s = 0; ok && s < 2u * sizeof(steps) / sizeof(steps[0]); s += 1)
            {
                uint32_t count = 0;
                const uint32_t step = steps[s / 2u];
                const bool taken = c_direct_test_tokens_mode(text, length, kinds, data, capacity, &count, true,
                                                             (CDirectTestMode){ .c23 = c->c23, .scan_step = step, .main_text = (s & 1u) != 0 });
                ok = taken == !c->leaves && (c->leaves || count == c->count);
                for (uint32_t t = 0; ok && !c->leaves && t < count && t < 12u; t += 1)
                {
                    const bool valued = kinds[t] == FTOK_INT_LIT || kinds[t] == FTOK_LPAREN;
                    ok = kinds[t] == c->kinds[t] && (!valued || data[t] == c->values[t]);
                }
                if (!ok)
                {
                    fprintf(stderr, "test-direct: directive lines: case %u (%.40s) after %u blanks and before %u, %u blocks a step, %s: %u tokens%s\n", i, c->text,
                            shift, padding, step, (s & 1u) != 0 ? "the main file" : "a file before it", count, taken ? "" : ", left");
                }
            }
        }
    }

    static const CDirectPassCase reductions[] = {
        { "", "#define VOID_CAST (void)\n#define CHECK(x) (VOID_CAST (0))\n{ CHECK(a > b); }", false, false, 3, { FTOK_LBRACE, FTOK_SEMI, FTOK_RBRACE }, { 0 } },
        { "", "#define CHECK(x) (LATER (0))\n#define LATER (void)\n{ CHECK(a); }", false, false, 11,
          { FTOK_LBRACE, FTOK_LPAREN, FTOK_LPAREN, FTOK_KW_VOID, FTOK_RPAREN, FTOK_LPAREN, FTOK_INT_LIT, FTOK_RPAREN, FTOK_RPAREN, FTOK_SEMI, FTOK_RBRACE },
          { 0, 1, 1, 0, 0, 1, 0 } },
    };
    // glibc's assert's shape, in the windows' text (a call in the file's last bytes is the engine's, which reduces
    // nothing): the reduction where the cast's macro was `(void)` when the macro was defined, and the body's tokens
    // where it was defined later, though the body is read at the macro's first use.
    for (uint32_t i = 0; ok && i < sizeof(reductions) / sizeof(reductions[0]); i += 1)
    {
        const CDirectPassCase* const c = reductions + i;
        for (uint32_t shift = 0; ok && shift < shifts; shift += 1)
        {
            const uint32_t length = (uint32_t)snprintf(text, text_size, "%*s%s%200s", (int)shift, "", c->text, "");
            uint32_t count = 0;
            ok = c_direct_test_step_tokens(text, length, shift & 1u, false, kinds, data, capacity, &count) && count == c->count;
            for (uint32_t t = 0; ok && t < count && t < 12u; t += 1)
            {
                ok = kinds[t] == c->kinds[t] && (kinds[t] != FTOK_LPAREN || data[t] == c->values[t]);
            }
            if (!ok)
            {
                fprintf(stderr, "test-direct: directive lines: reduction %u after %u blanks: %u tokens\n", i, shift, count);
            }
        }
    }

    // A definition's text is checked 64 bytes a step from the name's end, a number's run carried from one step to the
    // next: each body after 1 to 141 blanks, so that each of its bytes meets a step's end. A body the reader takes
    // gives its tokens, used; one it refuses leaves, unused.
    static const struct { const char* body; uint32_t count; } bodies[] = {
        { "(aaaa + 0x12abUL + 99 + 1234567u)", 9 },
        { "(\"a string\" + \"another\" + bbbb)", 7 },
        { "(aaaa + 0x12abGL + 99)", 0 },
        { "(aaaa + 0812 + 9)", 0 },
        { "(bbbb + 12ab)", 0 },
        { "(bbbb + 99uX)", 0 },
        { "(aaaa + __VA_OPT__)", 0 },
        { "(\"abc\" + \"de)", 0 },
        { "aaaa + bbbb ##", 0 },
        { "(aaaa + 'c + 1)", 0 },
    };
    for (uint32_t i = 0; ok && i < sizeof(bodies) / sizeof(bodies[0]); i += 1)
    {
        for (uint32_t blanks = 1; ok && blanks <= 141u; blanks += 1)
        {
            uint32_t length = (uint32_t)snprintf(text, text_size, "#define X%*s%s\n%s%200s", (int)blanks, "", bodies[i].body, bodies[i].count != 0 ? "X" : "", "");
            uint32_t count = 0;
            const bool taken = c_direct_test_step_tokens(text, length, 0, false, kinds, data, capacity, &count);
            ok = bodies[i].count != 0 ? taken && count == bodies[i].count : !taken;
            if (!ok)
            {
                fprintf(stderr, "test-direct: directive lines: body %u after %u blanks: %u tokens%s\n", i, blanks, count, taken ? "" : ", left");
            }
        }
    }

    // A body of more bytes than a definition leaves unread is the reader's, where it is defined.
    if (ok)
    {
        static const char name[] = "a_name_of_forty_five_bytes_and_no_other_merit";
        uint32_t length = (uint32_t)snprintf(text, text_size, "#define LONG (%s + %s + %s + %s + %s)\n", name, name, name, name, name);
        const uint32_t used_at = length;
        length += (uint32_t)snprintf(text + length, text_size - length, "#define BAD (%s + %s + %s + %s + %s + 08)\n%200s", name, name, name, name, name, "");
        uint32_t count = 0;
        ok = !c_direct_test_step_tokens(text, length, 0, false, kinds, data, capacity, &count);
        length = used_at + (uint32_t)snprintf(text + used_at, text_size - used_at, "LONG;%200s", "");
        ok = ok && c_direct_test_step_tokens(text, length, 0, false, kinds, data, capacity, &count) && count == 12u && kinds[0] == FTOK_LPAREN && kinds[11] == FTOK_SEMI;
        if (!ok)
        {
            fprintf(stderr, "test-direct: directive lines: a long body (%u tokens)\n", count);
        }
    }

    // A stray byte's token is no name's: its data, the byte, is no IdentId, whatever macro has that number. 120 macros
    // defined and used, so that the names' numbers from the seeds' on pass 255, and each byte from 0xc0 on in the text.
    if (ok)
    {
        enum { macros = 120, strays = 64, stray_capacity = 512, stray_size = 8192 };
        char* const stray_text = (char*)malloc(stray_size);
        uint8_t* const stray_kinds = (uint8_t*)malloc(stray_capacity);
        uint32_t* const stray_data = (uint32_t*)malloc(stray_capacity * sizeof(uint32_t));
        ok = stray_text != NULL && stray_kinds != NULL && stray_data != NULL;
        for (uint32_t mode = 0; ok && mode < 2u; mode += 1)
        {
            uint32_t length = 0;
            for (uint32_t i = 0; i < macros; i += 1)
            {
                length += (uint32_t)snprintf(stray_text + length, stray_size - length, "#define M%u %u\n", i, 1000u + i);
            }
            for (uint32_t i = 0; i < macros; i += 1)
            {
                length += (uint32_t)snprintf(stray_text + length, stray_size - length, "M%u ", i);
            }
            for (uint32_t i = 0; i < strays; i += 1)
            {
                stray_text[length++] = (char)(0xc0u + i);
                stray_text[length++] = ' ';
            }
            memset(stray_text + length, ' ', 200);
            length += 200u;
            uint32_t count = 0;
            ok = c_direct_test_tokens_mode(stray_text, length, stray_kinds, stray_data, stray_capacity, &count, true, (CDirectTestMode){ .main_text = mode != 0 }) &&
                 count == macros + strays;
            for (uint32_t i = 0; ok && i < macros + strays; i += 1)
            {
                ok = i < macros ? stray_kinds[i] == FTOK_INT_LIT && stray_data[i] == 1000u + i : stray_kinds[i] == FTOK_PP_OTHER && stray_data[i] == 0xc0u + i - macros;
            }
            if (!ok)
            {
                fprintf(stderr, "test-direct: directive lines: a stray byte's token among %u, %s\n", count, mode != 0 ? "the main file" : "a file before it");
            }
        }
        free(stray_text);
        free(stray_kinds);
        free(stray_data);
    }

    // The directives' names' table against the names the identifier table is seeded with, and the class table of a
    // definition's bytes against the classes it restates.
    FastArena arena = { 0 };
    FastIdentTable table = { 0 };
    ok = ok && fast_arena_init(&arena, UINT64_C(8) * 1024u * 1024u, true) && fast_ident_init(&table, &arena, true);
    uint32_t named = 0;
    for (uint32_t i = 0; ok && i < 32u; i += 1)
    {
        const FastDirectiveName* const name = fast_directive_names + i;
        if (name->key != 0)
        {
            char spelling[9] = { 0 };
            memcpy(spelling, &name->key, 8);
            const uint32_t id = fast_ident_intern_cstr(&table, spelling);
            ok = ((name->key * BUSTER_FDIRECTIVE_MULTIPLIER) >> 59) == i && id != 0 && table.entries[id].pp_kw == name->keyword && name->keyword >= FPP_KW_IF &&
                 name->keyword <= FPP_KW_ELIFNDEF;
            named += 1u;
        }
        else
        {
            ok = name->keyword == 0;
        }
    }
    ok = ok && named == 16u;
    fast_arena_destroy(&arena);
    for (uint32_t c = 0; ok && c < 128u; c += 1)
    {
        const uint8_t kind = fast_ascii_to_kind[c];
        const bool run = (fast_char_class[c] & 1u) != 0 && c != '$';
        const bool digit = (fast_char_class[c] & 4u) != 0;
        const bool blank = (fast_char_class[c] & 8u) != 0;
        const bool hex = ((c | 0x20u) >= 'a' && (c | 0x20u) <= 'f');
        const bool suffix = (c | 0x20u) == 'u' || (c | 0x20u) == 'l';
        const bool plain = blank || c == '"' || (kind > FTOK_STR_LIT && kind < 64u && kind != FTOK_HASH);
        const uint32_t expected = (run ? BUSTER_FDEFINE_RUN : 0u) | (digit ? BUSTER_FDEFINE_DIGIT : 0u) | (run && hex ? BUSTER_FDEFINE_HEX : 0u) |
                                  (run && suffix ? BUSTER_FDEFINE_SUFFIX : 0u) | (plain ? BUSTER_FDEFINE_PLAIN : 0u) | (blank ? BUSTER_FDEFINE_BLANK : 0u);
        ok = fast_define_class[c] == expected;
        if (!ok)
        {
            fprintf(stderr, "test-direct: directive lines: the class of byte %u is %u, not %u\n", c, (uint32_t)fast_define_class[c], expected);
        }
    }
    return ok;
}

// Definitions that wait for their names' first use (#3703): the predefines' and those of a file before the main one
// are bound where their names first enter the names' table, and mean what they meant when each was bound where it
// stood. Each case is a predefines' text and a text after it; the predefines' lines wait (200 blanks after them keep
// them out of the buffer's last bytes) or are the directives' reader's (no blank after them: the last bytes are
// fast_lex_one's), and the tokens are the same, by the text as a file before the main one and as the main file.
typedef struct CDirectWaitingCase CDirectWaitingCase;
struct CDirectWaitingCase
{
    const char* predefines;
    const char* text;
    bool leaves;             // the direct path leaves
    bool read_leaves;        // ... where the predefines' lines are read as they stand, and not where they wait
    uint32_t count;
    uint8_t kinds[12];
    uint32_t values[12];     // a number's value, a '(''s mark, else 0 and not compared
};

static bool c_direct_test_waiting(void)
{
    static const CDirectWaitingCase cases[] = {
        // A predefined macro used, one used by another's body, a function-like one, and a name none defines.
        { "#define A 1\n#define B A\n#define F(x) (x + A)\n", "B F(2) C", false, false, 7,
          { FTOK_INT_LIT, FTOK_LPAREN, FTOK_INT_LIT, FTOK_PLUS, FTOK_INT_LIT, FTOK_RPAREN, FTOK_IDENT }, { 1, 1, 2, 0, 1 } },
        // A number the direct path doesn't take leaves where its macro is used, and where its line is read as it stands.
        { "#define W 08\n#define N 7\n", "N", false, true, 1, { FTOK_INT_LIT }, { 7 } },
        { "#define W 08\n", "W", true, true, 0, { 0 }, { 0 } },
        // A name defined twice: the same definition, and another.
        { "#define A 1\n#define A 1\n", "A", false, false, 1, { FTOK_INT_LIT }, { 1 } },
        { "#define A 1\n#define A 2\n", "A", true, true, 0, { 0 }, { 0 } },
        { "#define F(x) x\n#define F(y) y\n", "a", true, true, 0, { 0 }, { 0 } },
        // A keyword's name is defined where it stands; a builtin's leaves.
        { "#define int long\n", "int x;", false, false, 3, { FTOK_KW_LONG, FTOK_IDENT, FTOK_SEMI }, { 0 } },
        { "#define defined 1\n", "x", true, true, 0, { 0 }, { 0 } },
        { "#define __LINE__ 3\n", "x", true, true, 0, { 0 }, { 0 } },
        // A name an earlier line's body used (that line has a comment: it is read where it stands) is in the table.
        { "#define P Q /* c */\n#define Q 5\n", "P", false, false, 1, { FTOK_INT_LIT }, { 5 } },
        // #undef, #ifdef, defined and a definition again find the macro that waits.
        { "#define A 1\n", "#undef A\nA", false, false, 1, { FTOK_IDENT }, { 0 } },
        { "#define A 1\n", "#ifdef A\n1\n#endif\n#undef A\n#ifdef A\n2\n#endif\n3", false, false, 2, { FTOK_INT_LIT, FTOK_INT_LIT }, { 1, 3 } },
        { "#define A 1\n", "#ifndef A\n1\n#else\n2\n#endif", false, false, 1, { FTOK_INT_LIT }, { 2 } },
        { "#define A 1\n", "#define A 1\nA", false, false, 1, { FTOK_INT_LIT }, { 1 } },
        { "#define A 1\n", "#define A 2\nA", true, true, 0, { 0 }, { 0 } },
        { "#define A 1\n", "#if defined(A) && !defined(B) && A == 1\n4\n#endif", false, false, 1, { FTOK_INT_LIT }, { 4 } },
        { "#define A 1\n#undef A\n#define B 2\n", "A B", false, false, 2, { FTOK_IDENT, FTOK_INT_LIT }, { 0, 2 } },
        { "#define A 1\n", "#if 0\nA\n#endif\nB", false, false, 1, { FTOK_IDENT }, { 0 } },
        // The predefines' __STDC macros are the full pipeline's builtins, bound where they stand or later.
        { "#define __STDC__ 1\n", "__STDC__", false, false, 1, { FTOK_INT_LIT }, { 1 } },
        { "#define __STDC__ 1\n", "#undef __STDC__\n", true, true, 0, { 0 }, { 0 } },
        { "#define __STDC__ 1\n", "#define __STDC__ 1\n", true, true, 0, { 0 }, { 0 } },
        // (... and where its name is in the table already, and its line is read where it stands.)
        { "#define Q 'a' __STDC__\n#define __STDC__ 1\n", "#undef __STDC__\n", true, true, 0, { 0 }, { 0 } },
        { "#define Q 'a' __STDC__\n#define __STDC__ 1\n", "__STDC__", false, false, 1, { FTOK_INT_LIT }, { 1 } },
        // "##" in a body that waits.
        { "#define C64(c) c##L\n#define U32(c) c ## U\n", "C64(5) U32(6)", false, false, 2, { FTOK_INT_I64, FTOK_INT_U32 }, { 0 } },
        // glibc's assert's shape: the reduction where the cast's macro was defined before the macro, whichever of
        // the two is the predefines', and its body's tokens where it was defined after.
        { "#define VOID_CAST (void)\n#define CHECK(x) (VOID_CAST (0))\n", "{ CHECK(a > b); }", false, false, 3, { FTOK_LBRACE, FTOK_SEMI, FTOK_RBRACE }, { 0 } },
        { "#define CHECK(x) (LATER (0))\n#define LATER (void)\n", "{ CHECK(a); }", false, false, 11,
          { FTOK_LBRACE, FTOK_LPAREN, FTOK_LPAREN, FTOK_KW_VOID, FTOK_RPAREN, FTOK_LPAREN, FTOK_INT_LIT, FTOK_RPAREN, FTOK_RPAREN, FTOK_SEMI, FTOK_RBRACE },
          { 0, 1, 1, 0, 0, 1, 0 } },
        { "#define VOID_CAST (void)\n", "#define CHECK(x) (VOID_CAST (0))\n{ CHECK(a); }", false, false, 3, { FTOK_LBRACE, FTOK_SEMI, FTOK_RBRACE }, { 0 } },
        { "#define CHECK(x) (LATER (0))\n", "#define LATER (void)\n{ CHECK(a); }", false, false, 11,
          { FTOK_LBRACE, FTOK_LPAREN, FTOK_LPAREN, FTOK_KW_VOID, FTOK_RPAREN, FTOK_LPAREN, FTOK_INT_LIT, FTOK_RPAREN, FTOK_RPAREN, FTOK_SEMI, FTOK_RBRACE },
          { 0, 1, 1, 0, 0, 1, 0 } },
        // Names of more than sixteen bytes that differ in their last, and a name that is another's end.
        { "#define a_name_of_more_than_16_bytes_1 1\n#define a_name_of_more_than_16_bytes_2 2\n",
          "a_name_of_more_than_16_bytes_2 a_name_of_more_than_16_bytes_1 a_name_of_more_than_16_bytes_3", false, false, 3,
          { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_IDENT }, { 2, 1, 0 } },
        { "#define ABC_DEF 1\n#define DEF 2\n#define F 3\n", "DEF ABC_DEF EF F BC_DEF", false, false, 5,
          { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_IDENT, FTOK_INT_LIT, FTOK_IDENT }, { 2, 1, 0, 3, 0 } },
        // A function-like macro's name without a call, empty bodies, and a string that holds a comment's start.
        { "#define F(x) x\n", "int F;", false, false, 3, { FTOK_KW_INT, FTOK_IDENT, FTOK_SEMI }, { 0 } },
        { "#define E\n#define E2 \n#define U \"http://x\"\n", "E E2 U x", false, false, 2, { FTOK_STR_LIT, FTOK_IDENT }, { 0 } },
        // `#  define` and a tab after it wait as `#define` and a space do.
        { "#  define A 1\n#\tdefine\tB\t2\n# define  C(x)  x\n", "A B C(3)", false, false, 3, { FTOK_INT_LIT, FTOK_INT_LIT, FTOK_INT_LIT }, { 1, 2, 3 } },
        // What the full pipeline diagnoses in a definition leaves where the macro is defined, used or not.
        { "#define A 1\n#define BAD(x) #y\n", "A", true, true, 0, { 0 }, { 0 } },
        { "#define A 1\n#define F(a, a) a\n", "A", true, true, 0, { 0 }, { 0 } },
        { "#define A 1\n#define X+1\n", "A", true, true, 0, { 0 }, { 0 } },
        { "#define A 1\n#define X ## y\n", "A", true, true, 0, { 0 }, { 0 } },
        { "#define A 1\n#define X \"abc\n", "A", true, true, 0, { 0 }, { 0 } },
        { "#define A 1\n#define X __VA_OPT__\n", "A", true, true, 0, { 0 }, { 0 } },
    };
    enum { capacity = 64, buffer_size = 2048 };
    uint8_t kinds[capacity];
    uint32_t data[capacity];
    char predefines[buffer_size];
    char text[buffer_size];
    bool ok = true;
    for (uint32_t i = 0; ok && i < sizeof(cases) / sizeof(cases[0]); i += 1)
    {
        const CDirectWaitingCase* const c = cases + i;
        const uint32_t text_length = (uint32_t)snprintf(text, buffer_size, "%s%200s", c->text, "");
        for (uint32_t layout = 0; ok && layout < 4u; layout += 1)
        {
            const bool waits = (layout & 1u) != 0;
            const uint32_t predefines_length = (uint32_t)snprintf(predefines, buffer_size, "%s%*s", c->predefines, waits ? 200 : 0, "");
            const bool leaves = waits ? c->leaves : c->read_leaves;
            uint32_t count = 0;
            const bool taken = c_direct_test_tokens_mode(text, text_length, kinds, data, capacity, &count, true,
                                                         (CDirectTestMode){ .main_text = (layout & 2u) != 0, .predefines = predefines, .predefines_length = predefines_length });
            ok = taken == !leaves && (leaves || count == c->count);
            for (uint32_t t = 0; ok && !leaves && t < count && t < 12u; t += 1)
            {
                const bool valued = kinds[t] == FTOK_INT_LIT || kinds[t] == FTOK_LPAREN;
                ok = kinds[t] == c->kinds[t] && (!valued || data[t] == c->values[t]);
            }
            if (!ok)
            {
                fprintf(stderr, "test-direct: waiting definitions: case %u (%.40s | %.40s), the predefines %s, the text %s: %u tokens%s\n", i, c->predefines, c->text,
                        waits ? "wait" : "are read", (layout & 2u) != 0 ? "the main file's" : "a file's before it", count, taken ? "" : ", left");
            }
        }
    }

    // 3,000 definitions, through the index's growths: the predefines', and a file's before the main one. Each fifth is
    // used, in another order, and a name none defines stays a name.
    enum { definitions = 3000, many_size = 96 * 1024, many_capacity = 1024 };
    char* const many = (char*)malloc(many_size);
    char* const uses = (char*)malloc(many_size);
    uint8_t* const many_kinds = (uint8_t*)malloc(many_capacity);
    uint32_t* const many_data = (uint32_t*)malloc(many_capacity * sizeof(uint32_t));
    ok = ok && many != NULL && uses != NULL && many_kinds != NULL && many_data != NULL;
    if (ok)
    {
        uint32_t length = 0;
        for (uint32_t i = 0; i < definitions; i += 1)
        {
            length += (uint32_t)snprintf(many + length, many_size - length, i % 3u == 0 ? "#define P%u %u\n" : i % 3u == 1 ? "#define a_long_name_of_a_macro_%u (%u)\n" : "#define F%u(x) %u\n", i, i);
        }
        const uint32_t defined_length = length;
        uint32_t uses_length = 0;
        uint32_t used = 0;
        for (uint32_t k = 0; k < definitions / 5u; k += 1)
        {
            const uint32_t i = (k * 7u % (definitions / 5u)) * 5u;
            uses_length += (uint32_t)snprintf(uses + uses_length, many_size - uses_length, i % 3u == 0 ? "P%u\n" : i % 3u == 1 ? "a_long_name_of_a_macro_%u\n" : "F%u(0)\n", i);
            used += 1u;
        }
        uses_length += (uint32_t)snprintf(uses + uses_length, many_size - uses_length, "P%u%200s", definitions, "");
        for (uint32_t mode = 0; ok && mode < 2u; mode += 1)
        {
            uint32_t count = 0;
            uint32_t run_length = uses_length;
            const char* run = uses;
            CDirectTestMode test_mode = { 0 };
            if (mode == 0)
            {
                // (The predefines' lines, then blanks: none of the lines is the buffer's last bytes'.)
                length = defined_length + (uint32_t)snprintf(many + defined_length, many_size - defined_length, "%200s", "");
                test_mode.predefines = many;
                test_mode.predefines_length = length;
            }
            else
            {
                memcpy(many + defined_length, uses, uses_length);
                run = many;
                run_length = defined_length + uses_length;
            }
            ok = c_direct_test_tokens_mode(run, run_length, many_kinds, many_data, many_capacity, &count, true, test_mode);
            // A name's use is its number (a parenthesized one's has its parentheses), then the name none defines.
            uint32_t at = 0;
            for (uint32_t k = 0; ok && k < used; k += 1)
            {
                const uint32_t i = (k * 7u % (definitions / 5u)) * 5u;
                const bool grouped = i % 3u == 1u;
                ok = at + (grouped ? 3u : 1u) <= count && (!grouped || (many_kinds[at] == FTOK_LPAREN && many_kinds[at + 2u] == FTOK_RPAREN)) &&
                     many_kinds[at + (grouped ? 1u : 0u)] == FTOK_INT_LIT && many_data[at + (grouped ? 1u : 0u)] == i;
                at += grouped ? 3u : 1u;
            }
            ok = ok && at + 1u == count && many_kinds[at] == FTOK_IDENT;
            if (!ok)
            {
                fprintf(stderr, "test-direct: waiting definitions: %u definitions, %s: %u tokens, %u compared\n", (uint32_t)definitions,
                        mode == 0 ? "the predefines'" : "a file's", count, at);
            }
        }
    }

    // Names the table has when their definitions come, 3,000 of them, so that some stand past their buckets' two
    // slots: each is used, defined, asked about and used again, and none of the definitions waits.
    if (ok)
    {
        uint32_t length = 0;
        for (uint32_t i = 0; i < definitions; i += 1)
        {
            length += (uint32_t)snprintf(many + length, many_size - length, "k%u\n", i);
        }
        for (uint32_t i = 0; i < definitions; i += 1)
        {
            length += (uint32_t)snprintf(many + length, many_size - length, "#define k%u %u\n", i, i);
        }
        length += (uint32_t)snprintf(many + length, many_size - length, "#if defined(k%u) && defined(k%u) && !defined(k%u)\n", 7u, definitions - 1u, (uint32_t)definitions);
        for (uint32_t i = 0; i < definitions; i += 97u)
        {
            length += (uint32_t)snprintf(many + length, many_size - length, "k%u\n", i);
        }
        length += (uint32_t)snprintf(many + length, many_size - length, "#endif\n%200s", "");
        enum { known_capacity = 4096 };
        uint8_t* const known_kinds = (uint8_t*)malloc(known_capacity);
        uint32_t* const known_data = (uint32_t*)malloc(known_capacity * sizeof(uint32_t));
        uint32_t count = 0;
        ok = known_kinds != NULL && known_data != NULL && c_direct_test_tokens_mode(many, length, known_kinds, known_data, known_capacity, &count, true, (CDirectTestMode){ 0 }) &&
             count == definitions + (definitions + 96u) / 97u;
        for (uint32_t t = 0; ok && t < count; t += 1)
        {
            ok = t < definitions ? known_kinds[t] == FTOK_IDENT : known_kinds[t] == FTOK_INT_LIT && known_data[t] == (t - definitions) * 97u;
        }
        if (!ok)
        {
            fprintf(stderr, "test-direct: waiting definitions: %u names used before their definitions: %u tokens\n", (uint32_t)definitions, count);
        }
        free(known_kinds);
        free(known_data);
    }

    // A condition that is a chain of operands, '!', "&&" and "||" has its value as its tokens come, and any other is
    // the evaluator's: 2,000 chains, each as it is and in parentheses, which make it the evaluator's, give the same
    // group. Its operands: a macro that is 1, 0 or 2, a name none defines, `defined` of each, integers.
    if (ok)
    {
        static const char* const operands[] = { "ONE", "ZERO", "TWO", "NONE", "defined(ONE)", "defined ZERO", "defined ( NONE )", "defined(WAITS)", "0", "1", "7", "0x0" };
        uint64_t state = UINT64_C(0x9e3779b97f4a7c15);
        for (uint32_t i = 0; ok && i < 2000u; i += 1)
        {
            char chain[512];
            uint32_t chain_length = 0;
            state = state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
            const uint32_t terms = 1u + (uint32_t)((state >> 16) % 7u);
            for (uint32_t k = 0; k < terms; k += 1)
            {
                state = state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
                const uint64_t pick = state >> 20;
                chain_length += (uint32_t)snprintf(chain + chain_length, sizeof(chain) - chain_length, "%s%s%s%s", k == 0 ? "" : (pick & 1u) != 0 ? " && " : " || ",
                                                   (pick & 6u) == 0 ? "!" : (pick & 14u) == 2u ? "!!" : (pick & 14u) == 10u ? "! " : "", operands[(pick >> 4) % 12u],
                                                   (pick & 0x700u) == 0 ? " /* c */" : "");
            }
            const uint32_t length = (uint32_t)snprintf(many, many_size,
                                                       "#define ONE 1\n#define ZERO 0\n#define TWO 2\n#define WAITS (1 + 1)\n#if %s\n1\n#else\n2\n#endif\n#if (%s)\n1\n#else\n2\n"
                                                       "#endif\n%200s",
                                                       chain, chain, "");
            for (uint32_t mode = 0; ok && mode < 2u; mode += 1)
            {
                uint32_t count = 0;
                ok = c_direct_test_tokens_mode(many, length, many_kinds, many_data, many_capacity, &count, true, (CDirectTestMode){ .main_text = mode != 0 }) && count == 2u &&
                     many_kinds[0] == FTOK_INT_LIT && many_kinds[1] == FTOK_INT_LIT && many_data[0] == many_data[1] && (many_data[0] == 1u || many_data[0] == 2u);
                if (!ok)
                {
                    fprintf(stderr, "test-direct: waiting definitions: the condition \"%s\", %s: %u tokens, %u and %u\n", chain, mode != 0 ? "the main file" : "a file before it",
                            count, count > 0 ? many_data[0] : 0u, count > 1 ? many_data[1] : 0u);
                }
            }
        }
    }

    // Directive lines closer than a block's sixteenth: null directives of two to six bytes, 11 to 32 of them a block, a
    // list's worth and more of them in a step, and a definition among them. The scan lists each (its marks), and its
    // step ends before its list is full (c_direct_test_scan_marks checks the words after the list).
    if (ok)
    {
        enum { nulls = 6000 };
        uint32_t length = 0;
        uint64_t state = UINT64_C(0x2545f4914f6cdd1d);
        for (uint32_t i = 0; i < nulls; i += 1)
        {
            state = state * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
            length += (uint32_t)snprintf(many + length, many_size - length, i == nulls / 2u ? "#define DENSE 9\n" : "#%*s\n", (int)((state >> 33) % 5u), "");
        }
        static const uint32_t scan_steps[] = { BUSTER_FSCAN_STEP_BLOCKS, 1, 7 };
        for (uint32_t s = 0; ok && s < sizeof(scan_steps) / sizeof(scan_steps[0]); s += 1)
        {
            uint32_t leave = 0;
            uint32_t doubts = 0;
            ok = c_direct_test_scan_marks((const uint8_t*)many, length, scan_steps[s], false, 0, 0, uses, &leave, &doubts) && leave == 0;
            for (uint32_t at = 0; ok && at < length; at += 1)
            {
                ok = (uses[at] == '#') == (many[at] == '#');
            }
            if (!ok)
            {
                fprintf(stderr, "test-direct: waiting definitions: the scan of %u directive lines, %u blocks a step\n", (uint32_t)nulls, scan_steps[s]);
            }
        }
        length += (uint32_t)snprintf(many + length, many_size - length, "DENSE __LINE__%200s", "");
        static const uint32_t steps[] = { 0, 1, 3 };
        for (uint32_t s = 0; ok && s < 2u * sizeof(steps) / sizeof(steps[0]); s += 1)
        {
            uint32_t count = 0;
            ok = c_direct_test_tokens_mode(many, length, many_kinds, many_data, many_capacity, &count, true,
                                           (CDirectTestMode){ .scan_step = steps[s / 2u], .main_text = (s & 1u) != 0 }) &&
                 count == 2u && many_kinds[0] == FTOK_INT_LIT && many_data[0] == 9u && many_kinds[1] == FTOK_INT_LIT && many_data[1] == nulls + 1u;
            if (!ok)
            {
                fprintf(stderr, "test-direct: waiting definitions: %u directive lines, %u blocks a step: %u tokens\n", (uint32_t)nulls, steps[s / 2u], count);
            }
        }
    }
    free(many);
    free(uses);
    free(many_kinds);
    free(many_data);
    return ok;
}

static bool c_direct_test_lexer(void)
{
    enum { capacity = 1024, buffer_size = 65536 };
    static const char* const separators[] = { " ", "\n", "/**/", " \t\n ", "/* a comment of some length, with a ' and a \" */ ", "\n\n// a line comment\n" };
    char* const buffer = (char*)malloc(buffer_size);
    uint8_t* const kinds = (uint8_t*)malloc(capacity);
    uint32_t* const data = (uint32_t*)malloc(capacity * sizeof(uint32_t));
    uint32_t* const first_data = (uint32_t*)malloc(capacity * sizeof(uint32_t));
    uint32_t* const first_content = (uint32_t*)malloc(capacity * sizeof(uint32_t));
    const uint32_t cases = (uint32_t)(sizeof(c_direct_lex_cases) / sizeof(c_direct_lex_cases[0]));
    bool ok = buffer != NULL && kinds != NULL && data != NULL && first_data != NULL && first_content != NULL && c_direct_test_classes() &&
              c_direct_test_window_numbers();
    bool have_first = false;
    for (uint32_t layout = 0; ok && layout < 3u * (uint32_t)(sizeof(separators) / sizeof(separators[0])); layout += 1)
    {
        const uint32_t s = layout / 3u;
        const uint32_t step_index = layout % 3u;
        for (uint32_t shift = 0; ok && shift < 131u; shift += 1)
        {
            uint32_t count = 0;
            const uint32_t length = c_direct_test_layout(buffer, shift, separators[s]);
            // Pass A by steps of its own size, and of one and three blocks: a window ends where a step does.
            static const uint32_t steps[] = { 0, 1, 3 };
            const uint32_t step = steps[step_index];
            ok = length < buffer_size && (step == 0 ? c_direct_test_tokens(buffer, length, kinds, data, capacity, &count) :
                                                     c_direct_test_content_tokens(buffer, length, step, kinds, data, capacity, &count));
            if (!ok)
            {
                fprintf(stderr, "test-direct: lexer: no tokens, separator %u, shift %u, step %u\n", s, shift, step);
            }
            uint32_t at = 0;
            for (uint32_t i = 0; ok && i < cases; i += 1)
            {
                for (uint32_t k = 0; ok && k < c_direct_lex_cases[i].count; k += 1)
                {
                    const uint8_t expected = c_direct_lex_cases[i].kinds[k];
                    ok = at < count && (expected == BUSTER_DIRECT_TEST_NUMBER ? c_direct_test_kind_is_number(kinds[at]) : kinds[at] == expected);
                    if (!ok)
                    {
                        fprintf(stderr, "test-direct: lexer: case \"%s\" token %u, separator %u, shift %u, step %u: kind %u, token %u of %u\n", c_direct_lex_cases[i].text, k,
                                s, shift, step, at < count ? (uint32_t)kinds[at] : 0u, at, count);
                    }
                    at += 1u;
                }
            }
            if (ok && at != count)
            {
                ok = false;
                fprintf(stderr, "test-direct: lexer: %u tokens for %u, separator %u, shift %u\n", count, at, s, shift);
            }
            // Every layout's data is the first one's: by pass A's own steps as it is (the names' ids and the literals'
            // places too), and by the other steps by content, against the first layout's by content.
            if (ok && !have_first)
            {
                uint32_t content_count = 0;
                memcpy(first_data, data, (size_t)count * sizeof(uint32_t));
                ok = c_direct_test_content_tokens(buffer, length, 0, kinds, first_content, capacity, &content_count) && content_count == count;
                have_first = true;
            }
            else if (ok && memcmp(step == 0 ? first_data : first_content, data, (size_t)count * sizeof(uint32_t)) != 0)
            {
                ok = false;
                fprintf(stderr, "test-direct: lexer: the tokens' data differ, separator %u, shift %u, step %u\n", s, shift, step);
            }
        }
    }
    // What the direct path leaves to the full compiler must be left at every offset too: an identifier a backslash and
    // a newline splice, a digit separator, and (#3577) a char16_t constant, whose type isn't int, and a number the full
    // pipeline refuses (`1..2`: an invalid suffix).
    for (uint32_t shift = 0; ok && shift < 131u; shift += 1)
    {
        static const char* const refused[] = { "ab\\\ncd", "1'000", "u'x'", "1..2" };
        for (uint32_t r = 0; ok && r < sizeof(refused) / sizeof(refused[0]); r += 1)
        {
            uint32_t count = 0;
            const uint32_t text_length = (uint32_t)strlen(refused[r]);
            memset(buffer, ' ', shift);
            memcpy(buffer + shift, refused[r], text_length);
            memset(buffer + shift + text_length, ' ', 100);
            buffer[shift + text_length + 100u] = '\n';
            ok = !c_direct_test_tokens(buffer, shift + text_length + 101u, kinds, data, capacity, &count);
            if (!ok)
            {
                fprintf(stderr, "test-direct: lexer: refused text %u was taken, shift %u\n", r, shift);
            }
        }
    }
    if (ok)
    {
        // A window's tokens start within 64 KB of its first byte: a comment that ends near that distance, and a stretch
        // of blanks, a literal and a comment longer than it between tokens, which go on in the next window.
        enum { long_size = 4 * 70000 + 400 };
        char* const text = (char*)malloc(long_size);
        uint32_t count = 0;
        uint32_t length = 0;
        ok = text != NULL;
        if (ok)
        {
            memcpy(text, "a /*", 4);
            length = 4u;
            // The comment ends just short of 64 KB, so that the tokens after it are past it.
            memset(text + length, 'x', 65530);
            length += 65530u;
            memcpy(text + length, "*/ b + c", 8);
            length += 8u;
            memset(text + length, ' ', 70000);
            length += 70000u;
            memcpy(text + length, "d \"", 3);
            length += 3u;
            memset(text + length, 'z', 70000);
            length += 70000u;
            memcpy(text + length, "\" e /*", 6);
            length += 6u;
            memset(text + length, '\n', 70000);
            length += 70000u;
            memcpy(text + length, "*/ b", 4);
            length += 4u;
            memset(text + length, ' ', 100);
            length += 100u;
            text[length++] = '\n';
            ok = c_direct_test_tokens(text, length, kinds, data, capacity, &count) && count == 8u && kinds[0] == FTOK_IDENT &&
                 kinds[1] == FTOK_IDENT && kinds[2] == FTOK_PLUS && kinds[3] == FTOK_IDENT && kinds[4] == FTOK_IDENT &&
                 kinds[5] == FTOK_STR_LIT && kinds[6] == FTOK_IDENT && kinds[7] == FTOK_IDENT && data[7] == data[1] && data[1] != data[0];
        }
        if (!ok)
        {
            fprintf(stderr, "test-direct: lexer: tokens more than 64 KB apart\n");
        }
        free(text);
    }
    if (ok)
    {
        // Two identifiers that differ in their last byte alone, past the 255 a window's token holds a length for.
        uint32_t count = 0;
        uint32_t length = 0;
        for (uint32_t i = 0; i < 3u; i += 1)
        {
            memset(buffer + length, 'x', 300);
            buffer[length + 300u] = i == 1u ? 'b' : 'a';
            buffer[length + 301u] = ' ';
            length += 302u;
        }
        memset(buffer + length, ' ', 100);
        buffer[length + 100u] = '\n';
        length += 101u;
        ok = c_direct_test_tokens(buffer, length, kinds, data, capacity, &count) && count == 3u && kinds[0] == FTOK_IDENT &&
             data[0] == data[2] && data[0] != data[1];
        if (!ok)
        {
            fprintf(stderr, "test-direct: lexer: identifiers of 301 bytes\n");
        }
    }
    if (ok)
    {
        // These spellings have the same length, head and tail. Both identifiers must survive
        // the in-place table growth triggered by the intervening macro definitions.
        static const char names[] = "abcdefghAijklmnop abcdefghBijklmnop abcdefghAijklmnop\n";
        uint32_t length = sizeof(names) - 1u;
        memcpy(buffer, names, length);
        for (uint32_t i = 0; i < 3200u; i += 1)
        {
            length += (uint32_t)snprintf(buffer + length, buffer_size - length, "#define V%u %u\n", i, i);
        }
        static const char tail[] = "V0 V3199\n";
        memcpy(buffer + length, tail, sizeof(tail) - 1u);
        length += sizeof(tail) - 1u;
        memcpy(buffer + length, names, sizeof(names) - 1u);
        length += sizeof(names) - 1u;
        uint32_t count = 0;
        ok = c_direct_test_tokens_sized(buffer, length, kinds, data, capacity, &count, true) && count == 8u &&
             kinds[0] == FTOK_IDENT && kinds[1] == FTOK_IDENT && data[0] != data[1] && data[0] == data[2] &&
             kinds[3] == FTOK_INT_LIT && data[3] == 0u && kinds[4] == FTOK_INT_LIT && data[4] == 3199u &&
             memcmp(data, data + 5u, 3u * sizeof(*data)) == 0;
        if (!ok) { fprintf(stderr, "test-direct: lexer: identifiers across table growth\n"); }
    }
    free(first_content);
    free(first_data);
    free(data);
    free(kinds);
    free(buffer);
    return ok;
}

// The macro calls' and the directives' tests (#3584). The directives' lines, the calls' arguments from the window and
// from an expansion's frames are read in bulk, and a token at a time where the window can't give them whole; what
// comes out must not depend on which. A case is a text and its output rendered (c_direct_test_render), each laid out at
// every offset of a block with each separator at its '@'s (and the defines' at theirs): a '$' in the rendering is a
// space where the uses' separator is text and nothing where it is empty, a '%' the same for the defines'. Then a call
// at each place across a window's end, and texts whose __LINE__ fixes where a reader leaves its line.
typedef struct CDirectMacroCase CDirectMacroCase;
struct CDirectMacroCase
{
    const char* text;
    const char* rendered;
};

// Strings longer than the window's length byte holds (fast_pp_window_convert refuses them).
#define BUSTER_DIRECT_TEST_LONG_X "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx" \
    "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx" \
    "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
#define BUSTER_DIRECT_TEST_LONG_Y "yyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyy" \
    "yyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyy" \
    "yyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyy"

static const char* const c_direct_macro_defines[] = {
    "#define F(a,@b)@a@+@b",
    "#define G(x)@F(x,@1)",
    "#define ID(x)@x",
    "#define S(x)@#x",
    "#define XS(x)@S(x)",
    "#define C(a,@b)@a@##@b",
    "#define BODY @a@+@b",
    "#define E0()@z",
    "#define E1(a)@[a]",
    "#define E2(a,@b)@[a@|@b]",
    "#define V(...)@f(__VA_ARGS__)",
    "#define W(a,@...)@g(a,@##@__VA_ARGS__)",
    "#define NV(a,@rest...)@h(a,@rest)",
    "#define P3(a,@b,@c)@c @b @a",
    "#define K(int)@int@*@2",
    "#define OPEN @F(",
    "#define FN @F",
    "#define TWICE(x)@x @x",
    "#define LONGS @\"" BUSTER_DIRECT_TEST_LONG_Y "\"",
    "#define NUMS @1.5@+@2e+3@+@0x1p-3",
    "#define CHARS @'a'@'\\n'",
    "#define MIX @x->y@<<=@z@...@\"s\"",
    "#define LONGS2 @\"" BUSTER_DIRECT_TEST_LONG_Y "\"@+@1",
    "#define WRAP(x)@[x]",
    "#define CAT3(a,@b)@z a##b",
    "#define NESTED @F((1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1),@2)",
};

static const CDirectMacroCase c_direct_macro_cases[] = {
    { "F(1,@2)", "1 + 2" },
    { "F(@a@,@b@)", "a + b" },
    { "F(F(1,2),@3)", "1 + 2 + 3" },
    { "F((1,@2),@(3))", "( 1 , 2 ) + ( 3 )" },
    { "G(2)", "2 + 1" },
    { "G(G(5))", "5 + 1 + 1" },
    { "ID(ID(ID(7)))", "7" },
    { "S(@a@+@b@)", "\"a$+$b\"" },
    { "S(@\"q\"@)", "\"\"q\"\"" },
    { "S(@F(1,@2)@)", "\"F(1,$2)\"" },
    { "XS(BODY)", "\"a%+%b\"" },
    { "XS(F(x,@y))", "\"x%+%y\"" },
    { "C(x,@1)", "x1" },
    { "C(,@y)", "y" },
    { "C(x,@)", "x" },
    { "C(<,@<=)", "<<=" },
    { "E0()", "z" },
    { "E0(@)", "z" },
    { "E1()", "[ ]" },
    { "E2(,)", "[ | ]" },
    { "E2(,@y)", "[ | y ]" },
    { "V()", "f ( )" },
    { "V(1)", "f ( 1 )" },
    { "V(1,@2,@3)", "f ( 1 , 2 , 3 )" },
    { "W(1)", "g ( 1 )" },
    { "NV(1,@2,@3)", "h ( 1 , 2 , 3 )" },
    { "P3(1,@2,@3)", "3 2 1" },
    { "K(5)", "5 * 2" },
    { "OPEN @1,@2)", "1 + 2" },
    { "FN@(3,@4)", "3 + 4" },
    { "TWICE(F(1,@2))", "1 + 2 1 + 2" },
    { "F(1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1,@2)", "1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 2" },
    { "F(1.5,@2e+3)", "1.5 + 2000" },
    { "F(0x1p-3,@'a')", "0.125 + 97" },
    { "ID(\"" BUSTER_DIRECT_TEST_LONG_X "\")", "\"" BUSTER_DIRECT_TEST_LONG_X "\"" },
    { "LONGS", "\"" BUSTER_DIRECT_TEST_LONG_Y "\"" },
    { "NUMS", "1.5 + 2000 + 0.125" },
    { "CHARS", "97 10" },
    { "MIX", "x -> y <<= z ... \"s\"" },
    { "F(@L'x',@2)", "120 + 2" },
    { "F(a // c\n,@b)", "a + b" },
    // '#' and '##' take their operand as written: it is not prescanned (no __COUNTER__ is spent there, no bad call
    // bails out). An argument's first token takes its parameter's space, and a pasted token its left operand's.
    { "S(__COUNTER__)@C(__COUNTER__ x,)@__COUNTER__", "\"__COUNTER__\" 0 x 1" },
    { "S(@ID(a,@b)@)", "\"ID(a,$b)\"" },
    { "XS(WRAP(@a))", "\"[a]\"" },
    { "XS(CAT3(@x,1))", "\"z x1\"" },
    { "S(@\"" BUSTER_DIRECT_TEST_LONG_X "\"@+@1@)", "\"\"" BUSTER_DIRECT_TEST_LONG_X "\"$+$1\"" },
    { "XS(LONGS2)", "\"\"" BUSTER_DIRECT_TEST_LONG_Y "\"%+%1\"" },
    { "F((1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1),@2)", "( 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 ) + 2" },
    { "NESTED", "( 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 + 1 ) + 2" },
};

// The output of a preprocessor run, a token a word between single spaces: a name as it is spelled, an integer by its
// value, a float with %g, a character constant by its code, a string's bytes between quotes, a punctuator as it is
// spelled. False where the rendering doesn't fit.
static bool c_direct_test_render(const FastPP* pp, char* out, uint32_t capacity)
{
    uint32_t n = 0;
    bool ok = true;
    for (uint32_t i = 0; ok && i < pp->out_count; i += 1)
    {
        const uint8_t kind = pp->out_kind[i];
        const uint32_t data = pp->out_data[i];
        char word[1024];
        uint32_t length = 0;
        if (kind == FTOK_INT_LIT || kind == FTOK_INT_U32 || kind == FTOK_CHAR_LIT)
        {
            length = (uint32_t)snprintf(word, sizeof(word), "%u", data);
        }
        else if (kind == FTOK_INT_I64 || kind == FTOK_INT_U64)
        {
            length = (uint32_t)snprintf(word, sizeof(word), "%llu", (unsigned long long)pp->num_pool[data]);
        }
        else if (kind == FTOK_FLOAT_LIT || kind == FTOK_FLOAT80)
        {
            double value = 0.0;
            memcpy(&value, pp->num_pool + data, sizeof(value));
            length = (uint32_t)snprintf(word, sizeof(word), "%g", value);
        }
        else if (kind == FTOK_STR_LIT)
        {
            const FastLitSlice slice = pp->lit_slices[data];
            ok = slice.length + 2u < sizeof(word);
            if (ok)
            {
                word[0] = '"';
                memcpy(word + 1, pp->lit_bytes + slice.offset, slice.length);
                word[slice.length + 1u] = '"';
                length = slice.length + 2u;
            }
        }
        else
        {
            const FastTok tok = fast_tok_make(kind, 0, 0, data);
            length = fast_tok_to_text(pp, tok, word, sizeof(word));
        }
        ok = ok && length != 0 && n + length + 2u < capacity;
        if (ok)
        {
            if (n != 0)
            {
                out[n++] = ' ';
            }
            memcpy(out + n, word, length);
            n += length;
        }
    }
    if (n < capacity)
    {
        out[n] = '\0';
    }
    return ok && n < capacity;
}

// The rendered output of preprocessing `text`; false where the preprocessor bails out.
static bool c_direct_test_rendered(const char* text, uint64_t length, char* out, uint32_t capacity)
{
    FastArena arena = { 0 };
    FastArena scratch = { 0 };
    bool ok = fast_arena_init(&arena, UINT64_C(32) * 1024u * 1024u, true) && fast_arena_init(&scratch, UINT64_C(6) * 1024u * 1024u, true);
    if (ok)
    {
        FastPP* pp = (FastPP*)fast_arena_alloc(&scratch, sizeof(FastPP), 64);
        ok = pp != NULL && fast_pp_init(pp, &arena, &scratch, false) && fast_pp_run_buffer(pp, "<test>", text, length) &&
             c_direct_test_render(pp, out, capacity);
        if (!ok && pp != NULL && pp->bailout)
        {
            fprintf(stderr, "test-direct: macros: the preprocessor bailed out: %s\n", pp->bailout_reason);
        }
    }
    fast_arena_destroy(&scratch);
    fast_arena_destroy(&arena);
    return ok;
}

// The rule by which the preprocessor leaves `text`, or NULL where it takes the text whole.
static const char* c_direct_test_bail_reason(const char* text, uint64_t length)
{
    FastArena arena = { 0 };
    FastArena scratch = { 0 };
    const char* reason = "setup";
    if (fast_arena_init(&arena, UINT64_C(32) * 1024u * 1024u, true) && fast_arena_init(&scratch, UINT64_C(6) * 1024u * 1024u, true))
    {
        FastPP* pp = (FastPP*)fast_arena_alloc(&scratch, sizeof(FastPP), 64);
        const bool ran = pp != NULL && fast_pp_init(pp, &arena, &scratch, false) && fast_pp_run_buffer(pp, "<test>", text, length);
        reason = pp != NULL && pp->bailout ? pp->bailout_reason : ran ? NULL : "setup";
    }
    fast_arena_destroy(&scratch);
    fast_arena_destroy(&arena);
    return reason;
}

// `text` with each '@' replaced by `separator`, appended at buffer[*io_length].
static void c_direct_test_put(char* buffer, uint32_t* io_length, const char* text, const char* separator)
{
    uint32_t n = *io_length;
    for (const char* c = text; *c != '\0'; c += 1)
    {
        if (*c == '@')
        {
            const uint32_t separator_length = (uint32_t)strlen(separator);
            memcpy(buffer + n, separator, separator_length);
            n += separator_length;
        }
        else
        {
            buffer[n++] = *c;
        }
    }
    *io_length = n;
}

// A runtime macro fixture either expands to its recorded tokens or leaves for the named reason. Padding moves the
// same call across the scan's blocks; a long tail makes it a window's call, and no tail exercises the file's end.
static bool c_direct_test_macro_argument_text(const char* text, uint32_t length, bool take, const char* expected)
{
    FastArena arena = { 0 };
    FastArena scratch = { 0 };
    bool ok = fast_arena_init(&arena, UINT64_C(32) * 1024u * 1024u, true) && fast_arena_init(&scratch, UINT64_C(6) * 1024u * 1024u, true);
    if (ok)
    {
        FastPP* const pp = (FastPP*)fast_arena_alloc(&scratch, sizeof(FastPP), 64);
        ok = pp != NULL && fast_pp_init(pp, &arena, &scratch, false);
        if (ok)
        {
            const bool expanded = fast_pp_run_buffer(pp, "<macro-argument-test>", text, length);
            char rendered[4096];
            ok = take ? expanded && c_direct_test_render(pp, rendered, sizeof(rendered)) && strcmp(rendered, expected) == 0 :
                        !expanded && pp->bailout && pp->bailout_reason != NULL && strcmp(pp->bailout_reason, expected) == 0;
        }
    }
    fast_arena_destroy(&scratch);
    fast_arena_destroy(&arena);
    return ok;
}

static bool c_direct_test_macro_arguments(const char* obj_path)
{
    static const uint32_t shifts[] = { 0u, 63u, 64u, 127u };
    FILE* const catalog = fopen("tests/direct/macro-arguments/catalog.tsv", "rb");
    bool ok = catalog != NULL;
    uint32_t cases = 0;
    char row[4096];
    while (ok && fgets(row, sizeof(row), catalog) != NULL)
    {
        char* const first = strchr(row, '\t');
        char* const second = first != NULL ? strchr(first + 1, '\t') : NULL;
        char* const newline = second != NULL ? strchr(second + 1, '\n') : NULL;
        ok = first != NULL && second != NULL && newline != NULL && strchr(second + 1, '\t') == NULL;
        if (ok)
        {
            *first = '\0';
            *second = '\0';
            *newline = '\0';
            const bool take = strcmp(first + 1, "take") == 0;
            ok = row[0] != '\0' && second[1] != '\0' && (take || strcmp(first + 1, "leave") == 0);
            char path[512];
            const int path_length = snprintf(path, sizeof(path), "tests/direct/macro-arguments/%s", row);
            ok = ok && path_length > 0 && (uint32_t)path_length < sizeof(path);
            FILE* const fixture = ok ? fopen(path, "rb") : NULL;
            char source[8192];
            const size_t length = fixture != NULL ? fread(source, 1, sizeof(source) - 1u, fixture) : 0u;
            ok = fixture != NULL && length > 0 && feof(fixture) && !ferror(fixture) && ok;
            if (fixture != NULL)
            {
                ok = fclose(fixture) == 0 && ok;
            }
            source[length] = '\0';
            for (uint32_t s = 0; ok && s < sizeof(shifts) / sizeof(shifts[0]); s += 1)
            {
                for (uint32_t tail = 0; ok && tail <= 100u; tail += 100u)
                {
                    char padded[8448];
                    memset(padded, ' ', shifts[s]);
                    memcpy(padded + shifts[s], source, length);
                    memset(padded + shifts[s] + length, ' ', tail);
                    ok = c_direct_test_macro_argument_text(padded, shifts[s] + (uint32_t)length + tail, take, second + 1);
                    if (!ok)
                    {
                        fprintf(stderr, "test-direct: macro argument fixture %s, shift %u, tail %u\n", row, shifts[s], tail);
                    }
                }
            }
            ok = ok && c_direct_test_compile_source(source, obj_path, take ? 0 : 1, NULL, NULL);
            if (!ok)
            {
                fprintf(stderr, "test-direct: macro argument fixture %s\n", row);
            }
            cases += 1u;
        }
    }
    if (catalog != NULL)
    {
        ok = !ferror(catalog) && ok;
        ok = fclose(catalog) == 0 && ok;
    }
    return ok && cases != 0;
}

static bool c_direct_test_macros(void)
{
    enum { buffer_size = 262144, rendered_size = 65536 };
    // The uses' separators and the defines' (which must not end a directive's line).
    static const char* const separators[][2] = {
        { "", "" }, { " ", " " }, { "\n", "/**/" }, { "/**/", "/* a comment\n over two lines */" }, { " \t ", "\t" },
        { "\n\n// a line comment\n", " /* c */ " },
    };
    const uint32_t defines = (uint32_t)(sizeof(c_direct_macro_defines) / sizeof(c_direct_macro_defines[0]));
    const uint32_t cases = (uint32_t)(sizeof(c_direct_macro_cases) / sizeof(c_direct_macro_cases[0]));
    char* const buffer = (char*)malloc(buffer_size);
    char* const expected = (char*)malloc(rendered_size);
    char* const rendered = (char*)malloc(rendered_size);
    bool ok = buffer != NULL && expected != NULL && rendered != NULL;
    for (uint32_t s = 0; ok && s < sizeof(separators) / sizeof(separators[0]); s += 1)
    {
        for (uint32_t shift = 0; ok && shift < 131u; shift += 1)
        {
            uint32_t length = 0;
            for (uint32_t d = 0; d < defines; d += 1)
            {
                memset(buffer + length, ' ', shift);
                length += shift;
                c_direct_test_put(buffer, &length, c_direct_macro_defines[d], separators[s][1]);
                buffer[length++] = '\n';
            }
            uint32_t e = 0;
            for (uint32_t i = 0; i < cases; i += 1)
            {
                memset(buffer + length, ' ', shift);
                length += shift;
                c_direct_test_put(buffer, &length, c_direct_macro_cases[i].text, separators[s][0]);
                buffer[length++] = '\n';
                for (const char* c = c_direct_macro_cases[i].rendered; *c != '\0'; c += 1)
                {
                    const bool use_space = *c == '$' && separators[s][0][0] != '\0';
                    const bool define_space = *c == '%' && separators[s][1][0] != '\0';
                    if (use_space || define_space || (*c != '$' && *c != '%'))
                    {
                        expected[e++] = use_space || define_space ? ' ' : *c;
                    }
                }
                expected[e] = ' ';
                e += c_direct_macro_cases[i].rendered[0] != '\0' ? 1u : 0u;
            }
            e -= e != 0 ? 1u : 0u;
            expected[e] = '\0';
            // The file's last 80 bytes are fast_lex_one's: the cases stand before them.
            memset(buffer + length, ' ', 100);
            length += 100u;
            buffer[length++] = '\n';
            ok = c_direct_test_rendered(buffer, length, rendered, rendered_size) && strcmp(rendered, expected) == 0;
            if (!ok)
            {
                fprintf(stderr, "test-direct: macros: separators %u, shift %u:\n  got      %s\n  expected %s\n", s, shift, rendered, expected);
            }
        }
    }
    // A call at each place across a window's end: the window holds 2,048 tokens, cut at a block's.
    for (uint32_t before = 1950u; ok && before < 2080u; before += 1)
    {
        uint32_t length = 0;
        c_direct_test_put(buffer, &length, "#define F(a, b) a + b\n#define S(x) #x\n", "");
        for (uint32_t i = 0; i < before; i += 1)
        {
            buffer[length++] = 'x';
            buffer[length++] = ' ';
        }
        c_direct_test_put(buffer, &length, "F(1, F(2, 3)) S( a  +  b ) F(\"s\", 'c')", "");
        memset(buffer + length, ' ', 100);
        length += 100u;
        buffer[length++] = '\n';
        ok = c_direct_test_rendered(buffer, length, rendered, rendered_size) &&
             strcmp(rendered + 2u * before, "1 + 2 + 3 \"a + b\" \"s\" + 99") == 0;
        if (!ok)
        {
            fprintf(stderr, "test-direct: macros: a call after %u tokens: %s\n", before, rendered + 2u * before);
        }
    }
    // Where a reader leaves the file's line: a call's arguments over lines (the line of its ')'), a define's line with
    // a comment over two lines and a splice, an #if's.
    static const CDirectMacroCase lines[] = {
        { "#define L(x) x __LINE__\nL(\n1\n)\n__LINE__\n", "1 4 5" },
        { "#define D1 1 /* a comment\nover two lines */ + 2\nD1 __LINE__\n", "1 + 2 3" },
        { "#define D2 a \\\n+ b\nD2 __LINE__\n", "a + b 3" },
        { "#if 1 /* c */ + \\\n2 == 3\nyes __LINE__\n#endif\n__LINE__\n", "yes 3 5" },
        { "#define F(a, b) a b\nF(__LINE__, __LINE__) __LINE__\n", "2 2 2" },
        // #3734: __LINE__ in a condition is the directive's line, in #if, #elif and a skipped group's #elif, written
        // there or through a macro.
        { "#if __LINE__ == 1\nyes\n#else\nno\n#endif\n", "yes" },
        { "x\n#if __LINE__ == 2 && 1\nyes __LINE__\n#elif __LINE__ == 4\nno\n#endif\n", "x yes 3" },
        { "#if 1\n#elif __LINE__\n#endif\n#if 0\n#elif __LINE__ == 5\nyes\n#else\nno\n#endif\n", "yes" },
        { "#if 0\n#if 1\n#endif\n#elif __LINE__ == 4\nyes __LINE__\n#endif\n", "yes 5" },
        { "#define L __LINE__\n#define LN() __LINE__\n#if L == 3 && LN() == 3\nyes\n#endif\n", "yes" },
        { "#line 10\n#if __LINE__ == 10\nyes __LINE__\n#endif\n", "yes 11" },
        { "#if __LINE__ == 1 /* c */ // d\nyes\n#endif\n__LINE__\n", "yes 4" },
        // A condition over two lines that expands no __LINE__ stays.
        { "#if defined(__LINE__) && \\\n1\nyes __LINE__\n#endif\n", "yes 3" },
    };
    for (uint32_t i = 0; ok && i < sizeof(lines) / sizeof(lines[0]); i += 1)
    {
        uint32_t length = 0;
        c_direct_test_put(buffer, &length, lines[i].text, "");
        memset(buffer + length, ' ', 100);
        length += 100u;
        buffer[length++] = '\n';
        ok = c_direct_test_rendered(buffer, length, rendered, rendered_size) && strcmp(rendered, lines[i].rendered) == 0;
        if (!ok)
        {
            fprintf(stderr, "test-direct: macros: lines case %u: %s\n", i, rendered);
        }
    }
    // #3734: the same conditions at each offset of a block of the windows and of the skipped group's scan.
    for (uint32_t k = 0; ok && k < 140u; k += 1)
    {
        const int length = snprintf(buffer, buffer_size, "%*s\n#if __LINE__ == 2\nyes\n#endif\n#if 0\n%*s\n#elif __LINE__ == 7\nyes\n#else\nno\n#endif\n%100s\n",
                                    (int)k, "", (int)k, "", "");
        ok = length > 0 && c_direct_test_rendered(buffer, (uint64_t)length, rendered, rendered_size) && strcmp(rendered, "yes yes") == 0;
        if (!ok)
        {
            fprintf(stderr, "test-direct: macros: __LINE__ in conditions at offset %u: %s\n", k, rendered);
        }
    }
    // A condition over several physical lines that expands a __LINE__ leaves: its tokens' lines are not kept.
    static const char* const spread[] = {
        "#if 1 && \\\n__LINE__ == 2\nyes\n#endif\n",
        "#if __LINE__ == 1 \\\n&& 1\nyes\n#endif\n",
        "#if __LINE__ /* a comment\nover two lines */ == 1\nyes\n#endif\n",
        "#if 0\n#elif 1 && \\\n__LINE__\nyes\n#endif\n",
        "#define L __LINE__\n#if L \\\n== 2\nyes\n#endif\n",
    };
    for (uint32_t i = 0; ok && i < sizeof(spread) / sizeof(spread[0]); i += 1)
    {
        const int length = snprintf(buffer, buffer_size, "%s%100s\n", spread[i], "");
        const char* const reason = length > 0 ? c_direct_test_bail_reason(buffer, (uint64_t)length) : NULL;
        ok = reason != NULL && strcmp(reason, "__LINE__ in a condition over several lines") == 0;
        if (!ok)
        {
            fprintf(stderr, "test-direct: macros: spread condition %u: %s\n", i, reason != NULL ? reason : "stays direct");
        }
    }
    free(rendered);
    free(expected);
    free(buffer);
    return ok;
}

// An object written over a longer file that was there is the object and nothing after it (#2850: the file is not
// truncated when it is opened).
static bool c_direct_test_overwrite(const char* obj_path)
{
    static const char source[] = "int answer(void) { return 42; }\n";
    uint32_t text_length = 0;
    uint32_t symbol_count = 0;
    bool ok = c_direct_test_compile_source_keep(source, obj_path, NULL, 0, &text_length, &symbol_count, NULL);
    struct stat fresh = { 0 };
    ok = ok && stat(obj_path, &fresh) == 0 && fresh.st_size > 0;
    if (ok)
    {
        // Twice the object's size of bytes that are no ELF file, then the same compile over them.
        FILE* const junk = fopen(obj_path, "wb");
        ok = junk != NULL;
        for (off_t i = 0; ok && i < fresh.st_size * 2; i += 1)
        {
            ok = fputc(0xa5, junk) != EOF;
        }
        ok = (junk == NULL || fclose(junk) == 0) && ok;
        uint64_t header_end = 0;
        ok = ok && c_direct_test_compile_source_keep(source, obj_path, NULL, 0, &text_length, &symbol_count, &header_end);
        struct stat over = { 0 };
        ok = ok && stat(obj_path, &over) == 0 && over.st_size == fresh.st_size && (uint64_t)over.st_size == header_end;
    }
    unlink(obj_path);
    return ok;
}

// The object's 4-byte .data section as a number, or UINT32_MAX where it has none.
static uint32_t c_direct_test_data_word(const char* obj_path)
{
    uint32_t result = UINT32_MAX;
    FILE* const object = fopen(obj_path, "rb");
    if (object != NULL)
    {
        Elf64_Ehdr eh;
        if (fread(&eh, 1, sizeof(eh), object) == sizeof(eh))
        {
            for (uint16_t i = 0; i < eh.e_shnum && result == UINT32_MAX; i += 1)
            {
                Elf64_Shdr sh;
                uint32_t value = 0;
                if (fseek(object, (long)(eh.e_shoff + (uint64_t)i * sizeof(sh)), SEEK_SET) == 0 && fread(&sh, 1, sizeof(sh), object) == sizeof(sh) &&
                    sh.sh_type == SHT_PROGBITS && (sh.sh_flags & (SHF_WRITE | SHF_EXECINSTR)) == SHF_WRITE && sh.sh_size == 4u &&
                    fseek(object, (long)sh.sh_offset, SEEK_SET) == 0 && fread(&value, 1, 4, object) == 4u)
                {
                    result = value;
                }
            }
        }
        fclose(object);
    }
    return result;
}

// A header that the search's second directory holds, included twice: the first directory is asked once and
// remembered as holding none (#2850), and both includes find the header. Then a header that the first directory does
// hold, whose path falls in the remembered one's slot of the table: it is another path, and is found.
static bool c_direct_test_include_search(const char* obj_path)
{
    char first[256];
    char second[256];
    char header[320];
    char missing[320];
    char other[320];
    char source[512];
    snprintf(first, sizeof(first), "/tmp/buster_direct_test_%d_a", (int)getpid());
    snprintf(second, sizeof(second), "/tmp/buster_direct_test_%d_b", (int)getpid());
    snprintf(header, sizeof(header), "%s/counted.h", second);
    const uint32_t missing_length = (uint32_t)snprintf(missing, sizeof(missing), "%s/counted.h", first);
    uint32_t other_number = 0;
    bool collides = false;
    while (!collides && other_number < 100000u)
    {
        other_number += 1u;
        const uint32_t other_length = (uint32_t)snprintf(other, sizeof(other), "%s/other%u.h", first, other_number);
        collides = ((fast_guard_hash(other, other_length) ^ fast_guard_hash(missing, missing_length)) & (BUSTER_FPP_MAX_MISSING - 1u)) == 0;
    }
    bool ok = collides && mkdir(first, 0700) == 0 && mkdir(second, 0700) == 0;
    if (ok)
    {
        FILE* const file = fopen(header, "wb");
        ok = file != NULL && fputs("COUNTED\n", file) != EOF;
        ok = (file == NULL || fclose(file) == 0) && ok;
        FILE* const other_file = fopen(other, "wb");
        ok = other_file != NULL && fputs("COUNTED\n", other_file) != EOF && ok;
        ok = (other_file == NULL || fclose(other_file) == 0) && ok;
    }
    if (ok)
    {
        // Each include adds one to the initializer: three of them make 3, which the object's .data holds.
        snprintf(source, sizeof(source),
                 "#define COUNTED +1\n"
                 "int counted = 0\n"
                 "#include <counted.h>\n"
                 "#include <counted.h>\n"
                 "#include <other%u.h>\n"
                 ";\n", other_number);
        const char* directories[2] = { first, second };
        uint32_t text_length = 0;
        uint32_t symbol_count = 0;
        ok = c_direct_test_compile_source_keep(source, obj_path, directories, 2, &text_length, &symbol_count, NULL);
        ok = ok && c_direct_test_data_word(obj_path) == 3u;
    }
    unlink(obj_path);
    unlink(header);
    unlink(other);
    rmdir(second);
    rmdir(first);
    return ok;
}

// A header read again (#3703): its second reading scans it whole and its record keeps the scan, which its later readings
// start with. One with no guard is read five times, with another group of its lines active each time, and holds what a
// scan decides: a comment with a quote and a '#' line, literals with comments' starts and a '#', a skipped group. It
// stands after 0 to 3 and 61 to 67 blanks, with a last newline and without, so that its last block ends in every way.
// One too long for a scan's buffers, which keeps none, is read three times. Each reading adds what its group holds to
// the initializer, which the object's .data has.
static bool c_direct_test_read_again(const char* obj_path)
{
    static const char header_text[] =
        "#ifndef PART\n"
        "#define PART 0\n"
        "#endif\n"
        "/* a comment with a \"quote, an 'apostrophe and a line that is no directive's:\n"
        "# define PART 100\n"
        "*/\n"
        "#if PART == 1\n"
        "+ 1 // one \" and '\n"
        "#elif PART == 2\n"
        "+ (int)sizeof(\"//x/*\") /* 6 */ + ('#' == 35)\n"
        "#else\n"
        "# if 0\n"
        "+ 1000 /* skipped */ + (int)sizeof(\"#else\") + '#'\n"
        "# endif\n"
        "+ 20\n"
        "#endif\n"
        "+ ((int)sizeof \"tail\" - 5)";
    static const char source[] =
        "int counted = 0\n"
        "#define PART 1\n"
        "#include <again.h>\n"
        "#undef PART\n"
        "#define PART 2\n"
        "#include <again.h>\n"
        "#undef PART\n"
        "#define PART 3\n"
        "#include <again.h>\n"
        "#undef PART\n"
        "#define PART 2\n"
        "#include <again.h>\n"
        "#undef PART\n"
        "#define PART 1\n"
        "#include <again.h>\n"
        "#include <long.h>\n"
        "#include <long.h>\n"
        "#include <long.h>\n"
        ";\n";
    static const uint32_t pads[] = { 0, 1, 2, 3, 61, 62, 63, 64, 65, 66, 67 };
    char directory[256];
    char header[320];
    char long_header[320];
    snprintf(directory, sizeof(directory), "/tmp/buster_direct_test_%d_again", (int)getpid());
    snprintf(header, sizeof(header), "%s/again.h", directory);
    snprintf(long_header, sizeof(long_header), "%s/long.h", directory);
    bool ok = mkdir(directory, 0700) == 0;
    if (ok)
    {
        // More than two steps' text: 40 KB.
        FILE* const file = fopen(long_header, "wb");
        ok = file != NULL;
        for (uint32_t line = 0; ok && line < 800u; line += 1)
        {
            ok = fprintf(file, "/* line %4u with a \"quote and an 'apostrophe */\n", line) > 0;
        }
        ok = ok && fputs("+ 2\n", file) != EOF;
        ok = (file == NULL || fclose(file) == 0) && ok;
    }
    for (uint32_t p = 0; ok && p < sizeof(pads) / sizeof(pads[0]); p += 1)
    {
        for (uint32_t newline = 0; ok && newline < 2u; newline += 1)
        {
            FILE* const file = fopen(header, "wb");
            ok = file != NULL && fprintf(file, "%*s%s%s", (int)pads[p], "", header_text, newline != 0 ? "\n" : "") > 0;
            ok = (file == NULL || fclose(file) == 0) && ok;
            const char* directories[1] = { directory };
            uint32_t text_length = 0;
            uint32_t symbol_count = 0;
            ok = ok && c_direct_test_compile_source_keep(source, obj_path, directories, 1, &text_length, &symbol_count, NULL);
            // 1, 7, 20, 7 and 1, and three times 2.
            const uint32_t counted = ok ? c_direct_test_data_word(obj_path) : 0u;
            if (ok && counted != 42u)
            {
                fprintf(stderr, "test-direct: a header read again, after %u blanks%s: %u for 42\n", pads[p], newline != 0 ? "" : " and with no last newline", counted);
                ok = false;
            }
            unlink(obj_path);
        }
    }
    unlink(obj_path);
    unlink(header);
    unlink(long_header);
    rmdir(directory);
    return ok;
}

// The process's mappings of the file at `path` (/proc/self/maps, which names it by its real path), or UINT32_MAX
// where they can't be read.
static uint32_t c_direct_test_mappings_of(const char* path)
{
    uint32_t count = UINT32_MAX;
    char real[PATH_MAX];
    FILE* const maps = realpath(path, real) != NULL ? fopen("/proc/self/maps", "r") : NULL;
    if (maps != NULL)
    {
        count = 0;
        const size_t length = strlen(real);
        char line[1024];
        while (fgets(line, sizeof(line), maps) != NULL)
        {
            const char* const name = strchr(line, '/');
            count += name != NULL && strncmp(name, real, length) == 0 && name[length] == '\n' ? 1u : 0u;
        }
        fclose(maps);
    }
    return count;
}

// The process's open descriptors below 1024.
static uint32_t c_direct_test_descriptors(void)
{
    uint32_t count = 0;
    for (int fd = 0; fd < 1024; fd += 1)
    {
        count += fcntl(fd, F_GETFD) != -1 ? 1u : 0u;
    }
    return count;
}

// The compile keeps the mappings of the files it reads (#3586): a header with no guard, which the search finds in its
// second directory past one that does not exist, is included twice and mapped once. A compile that keeps its arenas
// (`release` false, a process that exits next) leaves the mappings and the directories' descriptors to its exit; one
// that releases them, or that bails out to the full pipeline, unmaps and closes every one before it returns.
static bool c_direct_test_kept_files(void)
{
    char none[256];
    char directory[256];
    char header[320];
    char src_path[256];
    char obj_path[256];
    snprintf(none, sizeof(none), "/tmp/buster_direct_kept_%d_none", (int)getpid());
    snprintf(directory, sizeof(directory), "/tmp/buster_direct_kept_%d", (int)getpid());
    snprintf(header, sizeof(header), "%s/twice.h", directory);
    snprintf(src_path, sizeof(src_path), "/tmp/buster_direct_kept_%d.c", (int)getpid());
    snprintf(obj_path, sizeof(obj_path), "/tmp/buster_direct_kept_%d.o", (int)getpid());
    bool ok = mkdir(directory, 0700) == 0;
    if (ok)
    {
        FILE* const file = fopen(header, "wb");
        ok = file != NULL && fputs("+1\n", file) != EOF;
        ok = (file == NULL || fclose(file) == 0) && ok;
    }
    static const char* const sources[3] = {
        "int counted = 0\n#include <twice.h>\n#include <twice.h>\n;\n",
        "int counted = 0\n#include <twice.h>\n#include <twice.h>\n;\n",
        "int counted = 0\n#include <twice.h>\n#include <twice.h>\n;\n#error the full pipeline's\n",
    };
    static const bool releases[3] = { true, false, false };
    for (uint32_t c = 0; ok && c < 3u; c += 1)
    {
        FILE* const source = fopen(src_path, "wb");
        ok = source != NULL && fputs(sources[c], source) != EOF;
        ok = (source == NULL || fclose(source) == 0) && ok;
        unlink(obj_path);
        fflush(NULL);
        const pid_t child = ok ? fork() : -1;
        if (child == 0)
        {
            static const char predefines[] = "#define __x86_64__ 1\n#define __LP64__ 1\n#define __STDC__ 1\n#define __STDC_VERSION__ 201710L\n";
            static const uint8_t system_directories[2] = { 1, 1 };
            const char* const directories[2] = { none, directory };
            const CDirectRequest request = {
                .input_path = src_path,
                .output_path = obj_path,
                .predefines_text = predefines,
                .predefines_length = (uint32_t)(sizeof(predefines) - 1u),
                .directories = directories,
                .directory_system = system_directories,
                .directory_count = 2,
                .pic = true,
                .unwind_tables = true,
                .quiet = true,
                .release = releases[c],
            };
            const uint32_t descriptors = c_direct_test_descriptors();
            const int status = c_direct_try_compile(&request);
            const bool bails = c == 2u;
            const bool kept = !bails && !releases[c];
            const uint32_t header_maps = c_direct_test_mappings_of(header);
            const uint32_t source_maps = c_direct_test_mappings_of(src_path);
            const uint32_t open_after = c_direct_test_descriptors();
            bool child_ok = status == (bails ? 1 : 0);
            child_ok = child_ok && header_maps == (kept ? 1u : 0u) && source_maps == (kept ? 1u : 0u);
            // Kept: the two search directories' descriptors stay open; the first one, which does not exist, has none.
            child_ok = child_ok && open_after == descriptors + (kept ? 1u : 0u);
            child_ok = child_ok && (bails ? access(obj_path, F_OK) != 0 : c_direct_test_data_word(obj_path) == 2u);
            if (!child_ok)
            {
                fprintf(stderr, "test-direct: kept files, case %u: status %d, %u mappings of the header, %u of the source, %u descriptors (%u before)\n", c,
                        status, header_maps, source_maps, open_after, descriptors);
            }
            fflush(NULL);
            _exit(child_ok ? 0 : 1);
        }
        int status = 0;
        ok = ok && child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    unlink(src_path);
    unlink(obj_path);
    unlink(header);
    rmdir(directory);
    return ok;
}

// #3577: no initializer here overrides another or changes its value (the full pipeline's warnings). Each inline function
// is checked where it is defined, `unused` and `here` too, and only the ones a compiled function references are emitted,
// at the unit's end, in the order they become reachable.
static bool c_direct_test_tables_and_inline_bodies(const char* obj_path)
{
    static const char source[] =
        "unsigned char bytes[] = {0,1,22,33,44,55,66,77,88,99,100,111,122,133,144,155,"
        "0xff,030,8+2,[23]=7};\n"
        "unsigned short rows[2][17] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,"
        "17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,1};\n"
        "unsigned int decimals[] = {0,1,22,333,4444,55555,666666,7777777,88888888,"
        "9,10,11,12,13,14,15,123456789,(unsigned)2.5,3+4};\n"
        "unsigned long wide[] = {0xffffffffU,1,2,3,4,5,6,7,8,9,10,11,12,13,14,2147483648U,-2};\n"
        "static inline int a(int), b(int), c(int), d(int);\n"
        "static inline int a(int n){return n ? d(n-1) : 1;}\n"
        "static inline int b(int n){return n ? a(n-1)+c(n-1) : 2;}\n"
        "static inline int c(int n){return a(n); }\n"
        "static inline int d(int n){return b(n); }\n"
        "static inline int unused(void){return 3;}\n"
        "static inline int here(void){return 4;}\n"
        "int (*hook)(int)=b; int entry(int n){return hook(n); }\n";
    static const uint8_t bytes[24] = {0,1,22,33,44,55,66,77,88,99,100,111,122,133,144,155,255,24,10,[23]=7};
    static const uint16_t rows[34] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,1};
    static const uint32_t decimals[] = {0,1,22,333,4444,55555,666666,7777777,88888888,9,10,11,12,13,14,15,123456789,2,7};
    static const uint64_t wide[] = {UINT32_MAX,1,2,3,4,5,6,7,8,9,10,11,12,13,14,UINT32_C(2147483648),UINT64_MAX-1u};
    static const CDirectExpectedSymbol expected[] = {
        { "bytes", bytes, sizeof(bytes) },
        { "rows", rows, sizeof(rows) },
        { "decimals", decimals, sizeof(decimals) },
        { "wide", wide, sizeof(wide) },
        { "entry", NULL, 0 },
        { "b", NULL, 0 },
        { "c", NULL, 0 },
        { "a", NULL, 0 },
        { "d", NULL, 0 },
        { "unused", NULL, UINT32_MAX },
        { "here", NULL, UINT32_MAX },
        { NULL, NULL, 0 },
    };
    return c_direct_test_compile_source_with(source, obj_path, 0, NULL, 0, false, NULL, NULL, NULL, expected, NULL, 0, (CDirectTestMode){ 0 });
}

// ---------------------------------------------------------------------------------------------------------------------
// The symbols of a declaration's attributes and of inline definitions, as the full pipeline gives them (#3595)

typedef struct CDirectTestSymbol CDirectTestSymbol;
struct CDirectTestSymbol
{
    uint32_t count;
    uint8_t bind;
    uint8_t type;
    uint8_t visibility;
    uint16_t section;
    uint64_t value;
    uint64_t size;
};

// The symbols named `name` in the object at `path`: how many, and the first one's binding, type, visibility, section
// index, value and size.
static CDirectTestSymbol c_direct_test_symbol(const char* path, const char* name)
{
    CDirectTestSymbol result = { 0 };
    FILE* file = fopen(path, "rb");
    uint8_t* bytes = NULL;
    long size = 0;
    if (file != NULL && fseek(file, 0, SEEK_END) == 0 && (size = ftell(file)) > (long)sizeof(Elf64_Ehdr) && fseek(file, 0, SEEK_SET) == 0)
    {
        bytes = (uint8_t*)malloc((size_t)size);
        if (bytes != NULL && fread(bytes, 1, (size_t)size, file) != (size_t)size)
        {
            free(bytes);
            bytes = NULL;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    const Elf64_Ehdr* header = (const Elf64_Ehdr*)bytes;
    const bool sections = bytes != NULL && header->e_shoff + (uint64_t)header->e_shnum * sizeof(Elf64_Shdr) <= (uint64_t)size;
    for (uint16_t i = 0; sections && i < header->e_shnum; i += 1)
    {
        const Elf64_Shdr* table = (const Elf64_Shdr*)(bytes + header->e_shoff);
        if (table[i].sh_type == SHT_SYMTAB && table[i].sh_link < header->e_shnum && table[i].sh_offset + table[i].sh_size <= (uint64_t)size)
        {
            const Elf64_Shdr* strings = table + table[i].sh_link;
            const Elf64_Sym* symbols = (const Elf64_Sym*)(bytes + table[i].sh_offset);
            for (uint64_t k = 1; k < table[i].sh_size / sizeof(Elf64_Sym); k += 1)
            {
                const uint64_t at = strings->sh_offset + symbols[k].st_name;
                if (at + strlen(name) + 1u <= (uint64_t)size && strcmp((const char*)bytes + at, name) == 0)
                {
                    if (result.count == 0)
                    {
                        result.bind = ELF64_ST_BIND(symbols[k].st_info);
                        result.type = ELF64_ST_TYPE(symbols[k].st_info);
                        result.visibility = ELF64_ST_VISIBILITY(symbols[k].st_other);
                        result.section = symbols[k].st_shndx;
                        result.value = symbols[k].st_value;
                        result.size = symbols[k].st_size;
                    }
                    result.count += 1u;
                }
            }
        }
    }
    free(bytes);
    return result;
}

typedef struct CDirectDeclarationCase CDirectDeclarationCase;
struct CDirectDeclarationCase
{
    const char* source;
    const char* name;     // the symbol the case is about
    const char* absent;   // a name the object must not have, or NULL
    uint8_t bind;
    uint8_t visibility;
    bool defined;
};

// Each case's symbol as the full pipeline gives it: one symbol of the name, its binding and visibility, defined or not.
// The inline definitions follow C99's rules and gnu_inline's (an extern inline one with gnu_inline is never emitted, a
// C99 one only where a declaration without inline or with extern makes it external, whether or not it is called); an
// asm label is its literals joined (glibc's __REDIRECT is "" and the name); internal visibility is hidden, and a later
// declaration's visibility and weak join the symbol's; a block's declaration of a function names the file's.
static bool c_direct_test_declarations(const char* obj_path)
{
    static const CDirectDeclarationCase cases[] = {
        { "inline int f(void){return 7;}\nint g(void){return f();}\n", "f", NULL, STB_GLOBAL, STV_DEFAULT, false },
        { "inline int f(void){return 7;}\nint f(void);\nint g(void){return 1;}\n", "f", NULL, STB_GLOBAL, STV_DEFAULT, true },
        { "inline int f(void);\nint g(void){return f();}\ninline int f(void){return 7;}\nextern int f(void);\n", "f", NULL, STB_GLOBAL, STV_DEFAULT, true },
        { "inline int f(void);\ninline int f(void){return 7;}\nint (*p)(void) = f;\n", "f", NULL, STB_GLOBAL, STV_DEFAULT, false },
        { "extern inline int f(void){return 7;}\n", "f", NULL, STB_GLOBAL, STV_DEFAULT, true },
        { "extern inline __attribute__((gnu_inline)) int f(void){return 7;}\nint g(void){return f();}\n", "f", NULL, STB_GLOBAL, STV_DEFAULT, false },
        { "extern __inline __attribute__ ((__gnu_inline__)) int f(void){return 7;}\nint g(void){return 1;}\n", "g", "f", STB_GLOBAL, STV_DEFAULT, true },
        { "int f(void) __attribute__((gnu_inline));\nextern inline int f(void){return 7;}\nint g(void){return f();}\n", "f", NULL, STB_GLOBAL, STV_DEFAULT, false },
        { "inline __attribute__((gnu_inline)) int f(void){return 7;}\nint g(void){return 1;}\n", "f", NULL, STB_GLOBAL, STV_DEFAULT, true },
        { "extern inline __attribute__((gnu_inline)) int f(void){return 7;}\ninline int f(void);\nint g(void){return f();}\n", "f", NULL, STB_GLOBAL, STV_DEFAULT, true },
        { "extern inline __attribute__((gnu_inline)) int f(void){return 7;}\nint f(void){return 8;}\nint g(void){return f();}\n", "f", NULL, STB_GLOBAL, STV_DEFAULT, true },
        { "extern inline __attribute__((gnu_inline)) int f(void){return 7;}\nint f(void){return 8;}\ninline int f(void);\n", "f", NULL, STB_GLOBAL, STV_DEFAULT, true },
        { "static int f(void);\ninline int f(void){return 7;}\nint g(void){return f();}\n", "f", NULL, STB_LOCAL, STV_DEFAULT, true },
        { "static int f(void);\ninline int f(void){return 7;}\nint g(void){return 1;}\n", "g", "f", STB_GLOBAL, STV_DEFAULT, true },
        { "inline int f(void);\nint g(void){return f();}\ninline int f(void){return 7;}\n", "f", NULL, STB_GLOBAL, STV_DEFAULT, false },
        { "int scan(void) __asm__(\"\" \"__isoc99_scan\");\nint g(void){return scan();}\n", "__isoc99_scan", "scan", STB_GLOBAL, STV_DEFAULT, false },
        { "int h(void) __asm__(\"a\" \"b\" \"c\");\nint h(void){return 0;}\n", "abc", "a", STB_GLOBAL, STV_DEFAULT, true },
        { "int scan(void);\nint scan(void) __asm__(\"__isoc99_scan\");\nint g(void){return scan();}\n", "__isoc99_scan", "scan", STB_GLOBAL, STV_DEFAULT, false },
        { "int g(void) __attribute__((visibility(\"internal\")));\nint g(void){return 0;}\n", "g", NULL, STB_GLOBAL, STV_HIDDEN, true },
        { "__attribute__((visibility(\"hidden\"))) int g(void) __attribute__((visibility(\"default\")));\nint g(void){return 0;}\n", "g", NULL, STB_GLOBAL, STV_DEFAULT, true },
        { "int g(void) __attribute__((visibility(\"default\"), visibility(\"hidden\")));\nint g(void){return 0;}\n", "g", NULL, STB_GLOBAL, STV_HIDDEN, true },
        { "int g(void);\nint g(void) __attribute__((visibility(\"hidden\")));\nint g(void){return 0;}\n", "g", NULL, STB_GLOBAL, STV_HIDDEN, true },
        { "int v;\nextern int v __attribute__((visibility(\"protected\")));\nint r(void){return v;}\n", "v", NULL, STB_GLOBAL, STV_PROTECTED, true },
        { "int g(void);\nint g(void) __attribute__((weak));\nint g(void){return 0;}\n", "g", NULL, STB_WEAK, STV_DEFAULT, true },
        { "int g(void);\nint g(void) __attribute__((weak));\nint f(void){return g();}\n", "g", NULL, STB_WEAK, STV_DEFAULT, false },
        { "static int f(void){return 1;}\nint g(void){ int f(void); return f(); }\n", "f", NULL, STB_LOCAL, STV_DEFAULT, true },
        { "int f(void){return 1;}\nint g(void){ int f(void); return f(); }\n", "f", NULL, STB_GLOBAL, STV_DEFAULT, true },
        { "int x = 2;\nint g(void){ extern int x; return x; }\n", "x", NULL, STB_GLOBAL, STV_DEFAULT, true },
    };
    bool ok = true;
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(cases) / sizeof(cases[0])); i += 1)
    {
        const CDirectDeclarationCase* c = cases + i;
        ok = c_direct_test_compile_source_keep(c->source, obj_path, NULL, 0, NULL, NULL, NULL);
        const CDirectTestSymbol sym = c_direct_test_symbol(obj_path, c->name);
        ok = ok && sym.count == 1u && sym.bind == c->bind && sym.visibility == c->visibility && (sym.section != SHN_UNDEF) == c->defined &&
             (c->absent == NULL || c_direct_test_symbol(obj_path, c->absent).count == 0);
        unlink(obj_path);
        if (!ok)
        {
            fprintf(stderr, "test-direct: a declaration's symbol is not the full pipeline's: %s", c->source);
        }
    }
    // What the full pipeline refuses or warns of, and what the direct path leaves to it.
    static const char* const leaves[] = {
        "int g(void) __asm__();\nint g(void){return 0;}\n",
        "int g(void) __asm__(\"\");\nint g(void){return 0;}\n",
        "int g(void) __asm__(\"\" \"\");\nint g(void){return 0;}\n",
        "int g(void) __asm__(u8\"gg\");\nint g(void){return 0;}\n",
        "int g(void) __asm__(\"g\\x67\");\nint g(void){return 0;}\n",
        "int g(void) __attribute__((visibility(\"bogus\")));\nint g(void){return 0;}\n",
        "int g(void) __attribute__((visibility(\"hidden\\n\")));\nint g(void){return 0;}\n",
        "int g(void) __attribute__((visibility(\"\\x68idden\")));\nint g(void){return 0;}\n",
        "int g(void) __attribute__((visibility(\"\\150idden\")));\nint g(void){return 0;}\n",
        "int g(void) __attribute__((visibility(u8\"hidden\")));\nint g(void){return 0;}\n",
        "int g(void) __attribute__((visibility(\"hid\" \"den\")));\nint g(void){return 0;}\n",
        "int g(void) __attribute__((visibility(\"hidden\" \"x\")));\nint g(void){return 0;}\n",
        "int g(void) __attribute__((visibility(\"hidden\", 1)));\nint g(void){return 0;}\n",
        "int f(void){ L: __attribute__((visibility(\"hidden\"))); return 0; }\n",
        "typedef int T __attribute__((visibility(\"hidden\")));\n",
        "int f(void){ typedef int T __attribute__((visibility(\"hidden\"))); return 0; }\n",
        "int g(void) __attribute__((visibility(\"hidden\")));\nint g(void) __attribute__((visibility(\"default\")));\n",
        "int g(void) __asm__(\"a\");\nint g(void) __asm__(\"b\");\n",
        "int g(void);\nint f(void){return g();}\nint g(void) __attribute__((visibility(\"hidden\")));\n",
        "int g(void);\nint f(void){return g();}\nint g(void) __attribute__((weak));\n",
        "int g(void);\nint f(void){return g();}\nint g(void) __asm__(\"h\");\n",
        "inline int f(void){return 7;}\nint f(void){return 8;}\n",
        "inline int f(void){return 7;}\nint f(void) __attribute__((gnu_inline));\n",
        "extern inline __attribute__((gnu_inline)) int f(void){return 7;}\ninline int f(void){return 8;}\n",
        "int g(void){ int f(void); return f(); }\n",
        "int f(void);\nint g(void){ int f = 1; { int f(void); return f(); } }\n",
        "int f(void){return 1;}\nint g(void){ int f = 2; { int f(void); } return f; }\n",
        "int f(void);\nint g(void){ int f(void) __asm__(\"h\"); return f(); }\n",
        "static int x = 1;\nint g(void){ extern int x; return x; }\n",
    };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(leaves) / sizeof(leaves[0])); i += 1)
    {
        ok = c_direct_test_compile_source(leaves[i], obj_path, 1, NULL, NULL);
        if (!ok)
        {
            fprintf(stderr, "test-direct: a declaration the direct path took: %s", leaves[i]);
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// A list's separators and closers (#3601): member, enumerator, initializer, attribute, parameter and declarator lists,
// a for's step, a parameter's grouped declarator, a type name, a specifier list's named types and a pointer's
// qualifiers, as the full pipeline parses them. Each refused source was the direct path's on main, but the second, a
// record member list whose last `;` is missing, which hung it.

static bool c_direct_test_lists(const char* obj_path)
{
    // What the direct path still takes: trailing commas, unnamed bit-fields, attribute lists with commas, a for's comma
    // step, and a record with a flexible array member that no initializer reaches.
    static const char* const takes[] = {
        "struct S { int a, b; unsigned c : 3, : 2, d : 1; struct { int x, y; } p, q; };\nint f(struct S *s) { return s->a + s->q.y + (int)s->d; }\n",
        "enum E { A, B = 4, C, };\nint f(void) { return C; }\n",
        "int f(int n) { int a[3] = { 1, 2, 3, }; struct { int x; int y[2]; } s = { 1, { 2, 3 }, }; return a[n] + s.y[1]; }\n",
        "static const int t[2][2] = { { 1, 2 }, { 3, 4 }, };\nint f(int i) { return t[i][1]; }\n",
        "static struct { int x; char s[4]; } g = { .x = 1, .s = \"ab\", };\nint f(void) { return g.x; }\n",
        "int f(int n) { int x = { n }; char s[] = { \"abc\" }; return x + s[1]; }\n",
        "static int g = { 5 };\nint f(void) { return g; }\n",
        "__attribute__((noinline, cold)) static int h(int n) { return n + 1; }\nint f(int n) { return h(n); }\n",
        "struct __attribute__((aligned(8), packed)) P { char c; int i; };\nint f(struct P *p) { return p->i; }\n",
        "int f(int n) { int s = 0; for (int i = 0, j = n; i < n; i += 1, j -= 1) { s += j; } return s; }\n",
        "static int add(int a, int b) { return a + b; }\nint apply(int (*f)(int, int), int x) { return f(x, x); }\nint g(int x) { return apply(add, x); }\n",
        "int f(void *p, long n) { return (int)n + (int)sizeof(int[3]) + (int)sizeof(int (*)(void)) + *(int *)p; }\n",
        "struct A { int n; int v[]; };\nstatic struct A a = { 1 };\nint f(void) { struct A b = { 2 }; return a.n + b.n + (int)sizeof(struct A); }\n",
        "int f(int * const p, const char * restrict q, int * const volatile r) { return *p + *q + *r; }\n",
        "typedef int T;\nint f(void) { int s = 0; for (T i = 0, j = 1; i < 3; i++) { s += j; } return s; }\n",
        "unsigned __int128 x;\n__int128 y;\n__builtin_va_list v;\n",
    };
    bool ok = true;
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(takes) / sizeof(takes[0])); i += 1)
    {
        ok = c_direct_test_compile_source(takes[i], obj_path, 0, NULL, NULL);
        if (!ok)
        {
            fprintf(stderr, "test-direct: a list the direct path left: %s", takes[i]);
        }
    }
    // What the full pipeline refuses (each but the second; there it takes the missing `;`, which the direct path leaves).
    static const char* const leaves[] = {
        "struct S { int a b; };\nint f(struct S *s) { return s->a; }\n",
        "struct S { struct { short h; } w };\nint f(struct S *s) { return s->w.h; }\n",
        "struct S { struct { short h; } v w; };\nint f(struct S *s) { return s->v.h; }\n",
        "struct S { unsigned long long a : 51, , b : 40; };\nint f(struct S *s) { return (int)s->b; }\n",
        "struct S { int *; int a; };\nint f(struct S *s) { return s->a; }\n",
        "enum E { A B, C };\nint f(void) { return C; }\n",
        "int f(int n) { int a[2] = { 7 7 }; return a[n]; }\n",
        "int f(int n) { int a[2][1] = { { 1 } { 2 } }; return a[n][0]; }\n",
        "int f(int n) { struct { int a[1]; int y; } s = { { 1 } .y = 2 }; return s.y + n; }\n",
        "static int t[2] = { 7 7 };\nint f(int i) { return t[i]; }\n",
        "static struct { int a[1]; int y; } g = { { 1 } .y = 2 };\nint f(void) { return g.y; }\n",
        "static struct { int x; int y; } g = { .x = { 1, .y = 2 };\nint f(void) { return g.y; }\n",
        "static int g = { 5;\nint f(void) { return g; }\n",
        "__attribute__((noinline noinline)) static int h(int n) { return n + 1; }\nint f(int n) { return h(n); }\n",
        "struct __attribute__((aligned(8) packed)) P { char c; int i; };\nint f(struct P *p) { return p->i; }\n",
        "int f(int n) { int s = 0; for (int i = 0; i < n; ++i i) { s += i; } return s; }\n",
        "static int add(int a, int b) { return a + b; }\nint apply(int (*f (int, int), int x) { return f(x, x); }\n",
        "enum color { red, green };\nint f(int i) { return (int)(enum color color)(i); }\n",
        "int f(int n) { return (int)sizeof(int x); }\n",
        "struct A { int n; int v[]; };\nint f(int n) { struct A a = { n, { 2 } }; return a.n; }\n",
        "struct A { int n; int v[]; };\nstatic struct A a = { 1, { 2, 3 } };\nint f(void) { return a.n; }\n",
        "struct A { int n; int v[]; };\nstatic struct A a = { .v = { 2 } };\nint f(void) { return a.n; }\n",
        "struct S { int a, ; };\nint f(struct S *s) { return s->a; }\n",
        "struct S { int a : 3, ; };\nint f(struct S *s) { return s->a; }\n",
        "int f(void) { int s = 0; for (int i = 0, ; i < 3; i++) { s += i; } return s; }\n",
        "typedef int T;\nint f(void) { int s = 0; for (T T j = 0; j < 3; j++) { s += j; } return s; }\n",
        "__int128 __int128 x;\n",
        "__int128_t x;\n__int128_t __int128_t y;\n",
        "int f(void) { int * const const p = 0; return p != 0; }\n",
        "int f(int * restrict restrict p) { return *p; }\n",
        "int f(char * const const a[]) { return a[0][0]; }\n",
        "void g(int a, );\n",
        "int f(void) { return (int)sizeof(int (*)(int, )); }\n",
    };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(leaves) / sizeof(leaves[0])); i += 1)
    {
        ok = c_direct_test_compile_source(leaves[i], obj_path, 1, NULL, NULL);
        if (!ok)
        {
            fprintf(stderr, "test-direct: a list the direct path took: %s", leaves[i]);
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// GNU's alias attribute and typeof(name) (#3592)

// Whether `alias` is defined where `target` is, with `bind` and `type`.
static bool c_direct_test_alias_of(const char* path, const char* alias, const char* target, uint8_t bind, uint8_t type)
{
    const CDirectTestSymbol a = c_direct_test_symbol(path, alias);
    const CDirectTestSymbol t = c_direct_test_symbol(path, target);
    return a.count == 1u && t.count == 1u && a.bind == bind && a.type == type && t.type == type && a.section != SHN_UNDEF &&
           a.section == t.section && a.value == t.value && a.size == t.size && t.size != 0;
}

// weak_alias(old, new) as musl writes it, of functions and objects: an alias of a function a header declared, of an
// initialized and a tentative object, of a static function and of a static inline one only the alias reaches, one
// declared before its target, and typeof of a typedef name. Each alias is defined at its target's place; an alias in
// any other place, or of a target the unit doesn't define, leaves the direct path.
static bool c_direct_test_aliases(const char* obj_path)
{
    static const char functions[] =
        "char* crypt_like(const char* k);\n"
        "char* __crypt_like(const char* k) { return (char*)k + 1; }\n"
        "extern __typeof(__crypt_like) crypt_like __attribute__((__weak__, __alias__(\"__crypt_like\")));\n"
        "char* use(void) { return crypt_like(\"xy\"); }\n"
        "static int helper(void) { return 3; }\n"
        "extern __typeof(helper) exported __attribute__((alias(\"helper\"), visibility(\"hidden\")));\n"
        "static inline int tiny(void) { return 7; }\n"
        "extern __typeof(tiny) tiny_alias __attribute__((alias(\"tiny\")));\n"
        "int later(void);\n"
        "extern __typeof(later) early __attribute__((alias(\"later\")));\n"
        "int later(void) { return 9; }\n"
        "int called(void);\n"
        "int use_called(void) { return called(); }\n"
        "int body(void) { return 5; }\n"
        "extern __typeof(body) called __attribute__((weak, alias(\"body\")));\n";
    static const char objects[] =
        "char** __env_like = 0;\n"
        "extern char** env_like;\n"
        "extern __typeof(__env_like) env_like __attribute__((weak, alias(\"__env_like\")));\n"
        "int counter;\n"
        "extern __typeof(counter) count2 __attribute__((alias(\"counter\")));\n"
        "const long table[3] = { 1, 2, 3 };\n"
        "extern __typeof(table) table2 __attribute__((alias(\"table\")));\n"
        "char*** where(void) { return &env_like; }\n"
        "typedef long Wide;\n"
        "__typeof(Wide) wide = 3;\n";
    uint32_t text = 0;
    uint32_t symbols = 0;
    bool ok = c_direct_test_compile_source_keep(functions, obj_path, NULL, 0, &text, &symbols, NULL);
    ok = ok && c_direct_test_alias_of(obj_path, "crypt_like", "__crypt_like", STB_WEAK, STT_FUNC) &&
         c_direct_test_alias_of(obj_path, "exported", "helper", STB_GLOBAL, STT_FUNC) && c_direct_test_symbol(obj_path, "exported").visibility == STV_HIDDEN &&
         c_direct_test_symbol(obj_path, "helper").bind == STB_LOCAL && c_direct_test_alias_of(obj_path, "tiny_alias", "tiny", STB_GLOBAL, STT_FUNC) &&
         c_direct_test_alias_of(obj_path, "early", "later", STB_GLOBAL, STT_FUNC) &&
         c_direct_test_alias_of(obj_path, "called", "body", STB_WEAK, STT_FUNC);
    unlink(obj_path);
    ok = ok && c_direct_test_compile_source_keep(objects, obj_path, NULL, 0, &text, &symbols, NULL);
    ok = ok && c_direct_test_alias_of(obj_path, "env_like", "__env_like", STB_WEAK, STT_OBJECT) &&
         c_direct_test_alias_of(obj_path, "count2", "counter", STB_GLOBAL, STT_OBJECT) &&
         c_direct_test_alias_of(obj_path, "table2", "table", STB_GLOBAL, STT_OBJECT) && c_direct_test_symbol(obj_path, "wide").size == 8u;
    unlink(obj_path);
    static const char* const leaves[] = {
        "int ext(void);\nextern __typeof(ext) a __attribute__((alias(\"ext\")));\n",
        "extern int a __attribute__((alias(\"nothing\")));\n",
        "int g(void) { return 0; }\nint __attribute__((alias(\"g\"))) f(void) { return 1; }\n",
        "int g(void) { return 0; }\nint f(void) { extern int a __attribute__((alias(\"g\"))); return 0; }\n",
        "int g(void) { return 0; }\nextern __typeof(g) a __attribute__((alias(g)));\n",
        "int g(void) { return 0; }\nextern __typeof(g) a __attribute__((alias(\"g\" \"\")));\n",
        "int g(void) { return 0; }\nextern __typeof(g) a __attribute__((alias(\"a b\")));\n",
        "int g(void) { return 0; }\nextern __typeof(g) a __attribute__((alias(\"\")));\n",
        "int g(void) { return 0; }\nextern __typeof(g) a __attribute__((alias(u8\"g\")));\n",
        "int g(void) { return 0; }\nextern __typeof(g) a __attribute__((alias(\"\\x67\")));\n",
        "int g(void) { return 0; }\nextern __typeof(g) a __asm__(\"b\") __attribute__((alias(\"g\")));\n",
        "int g(void) { return 0; }\nstatic int f(void);\nextern __typeof(g) f __attribute__((alias(\"g\")));\n",
        "inline int f(void) { return 7; }\nint g(void) { return 0; }\nextern __typeof(g) f __attribute__((alias(\"g\")));\n",
        "int g(void) { return 0; }\nint h(void) __attribute__((alias(\"g\")));\nint h(void) { return 1; }\n",
        "int g(void) { return 0; }\nint h(void) __attribute__((alias(\"g\")));\nint h(void) __attribute__((alias(\"g\")));\n",
        "int g(void) { return 0; }\nint h(void) __attribute__((alias(\"g\")));\nint h(void) __attribute__((used));\n",
        "int x = 1;\nextern __typeof(x) y __attribute__((alias(\"x\")));\nint y = 2;\n",
        "int x = 1;\nextern __typeof(x) y __attribute__((alias(\"x\")));\nint y;\n",
        "int g(void) { return 0; }\nstruct S { int x __attribute__((alias(\"g\"))); };\n",
        "int g(void) { return 0; }\nvoid f(int x __attribute__((alias(\"g\"))));\n",
        "int g = 1;\nint f(void) { static int s __attribute__((alias(\"g\"))); return s; }\n",
        "int g(void) { return 0; }\nint f(void) { int x __attribute__((alias(\"g\"))) = 1; return x; }\n",
        "int g(void) { return 0; }\ntypedef int T __attribute__((alias(\"g\")));\n",
        "int g(void) { return 0; }\nstatic __typeof(g) a __attribute__((alias(\"g\")));\n",
        "int g(void) { return 0; }\nextern __typeof(g) a __attribute__((alias(\"g\")));\nextern __typeof(g) b __attribute__((alias(\"a\")));\n",
        "int x = 1;\nextern int f(void) __attribute__((alias(\"x\")));\n",
        "int x = 1;\nextern __typeof(x) y __attribute__((alias(\"x\"))) = 2;\n",
        "int x = 1;\nint y;\nextern __typeof(x) y __attribute__((alias(\"x\")));\n",
        "int g(void) { return 0; }\nint f(void);\nint f(void) { return 1; }\nextern __typeof(g) f __attribute__((alias(\"g\")));\n",
        "int g(void) __asm__(\"g_label\");\nint g(void) { return 0; }\nextern __typeof(g) a __attribute__((alias(\"g\")));\n",
        "int x;\nunsigned __typeof(x) y;\n",
        "__typeof(1 + 2) z;\n",
        "__typeof(undeclared) z;\n",
    };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(leaves) / sizeof(leaves[0])); i += 1)
    {
        ok = c_direct_test_compile_source(leaves[i], obj_path, 1, NULL, NULL);
        if (!ok)
        {
            fprintf(stderr, "test-direct: an alias case the direct path took: %s", leaves[i]);
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// A declaration's specifiers that the direct path doesn't take (#3599)

// A declaration without a type specifier is implicit int, which C99 refused, or C23's auto, whose type is its
// initializer's; two storage classes, or one where none may stand, are refused or warned of; a for's static, extern or
// typedef declaration declares no automatic object. Each leaves the direct path. What C17 and C23 take stays on it.
static bool c_direct_test_specifiers(const char* obj_path)
{
    static const char* const leaves[] = {
        "int f(void) { auto x = 1.5; return (int)x; }\n",
        "static auto z = 2.5;\n",
        "int f(void) { const x = 3; return x; }\n",
        "static y = 4;\n",
        "int f(a, b);\n",
        "int g(void) { register static int z = 1; return z; }\n",
        "static extern int u;\n",
        "extern static int u;\n",
        "typedef static int T;\n",
        "int h(void) { auto static int s = 1; return s; }\n",
        "static static int x;\n",
        "register int w;\n",
        "auto int v;\n",
        "void k(static int p) { }\n",
        "void k(auto int p) { }\n",
        "void k(inline int p) { }\n",
        "void k(_Noreturn int p) { }\n",
        "void k(typedef int p) { }\n",
        "void k(void (*cb)(static int)) { }\n",
        "struct S { static int m; };\n",
        "struct S { register int m; };\n",
        "int f(void) { return sizeof(static int); }\n",
        "int f(void) { for (static int i = 0; i < 2; i++) {} return 0; }\n",
        "int f(void) { for (extern int i; ;) {} return 0; }\n",
        "int f(void) { for (typedef int T; ;) {} return 0; }\n",
        "int f(void) { inline int x = 0; return x; }\n",
        "inline int g;\n",
        "_Noreturn int h;\n",
        "typedef inline int T;\n",
        "typedef inline void F(void);\n",
        "int f(void) { typedef _Noreturn void G(void); return 0; }\n",
    };
    static const char kept[] =
        "int e;\n"
        "void k(register int p) { (void)p; }\n"
        "int f1(void) { int n = 0; for (register int i = 0; i < 2; i++) { n += i; } for (auto int j = 0; j < 2; j++) { n += j; } return n; }\n"
        "int f2(void) { auto int x = 1; register long y = 2; static int z; extern int e; typedef int T; T t = 0; return x + (int)y + z + t + e; }\n"
        "static inline int g(void) { return 1; }\n"
        "_Noreturn void die(void);\n"
        "typedef unsigned T2;\n"
        "signed s;\n"
        "unsigned u;\n"
        "short sh;\n"
        "long long ll;\n"
        "int f3(void) { signed a = 1; unsigned b = 2; const long c = 3; return a + (int)b + (int)c + g(); }\n"
        "struct S2 { unsigned : 3; int m; };\n"
        "int f4(void) { return (int)sizeof(const int); }\n"
        "void cb_user(void (*cb)(register int));\n"
        "__extension__ typedef unsigned long long U64;\n";
    bool ok = true;
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(leaves) / sizeof(leaves[0])); i += 1)
    {
        ok = c_direct_test_compile_source(leaves[i], obj_path, 1, NULL, NULL);
        if (!ok)
        {
            fprintf(stderr, "test-direct: a declaration's specifiers the direct path took: %s", leaves[i]);
        }
    }
    const CDirectTestMode c23 = { .c23 = true };
    ok = ok && c_direct_test_compile_mode("int f(void) { auto x = 1.5; return (int)(x * 2); }\n", obj_path, 1, NULL, NULL, c23) &&
         c_direct_test_compile_mode("static auto z = 2.5;\n", obj_path, 1, NULL, NULL, c23) &&
         c_direct_test_compile_source(kept, obj_path, 0, NULL, NULL) && c_direct_test_compile_mode(kept, obj_path, 0, NULL, NULL, c23);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Raw string literals (#3600) and the literals of a directive's line the direct path doesn't lex (#3603)

typedef struct CDirectRawCase CDirectRawCase;
struct CDirectRawCase
{
    const char* source;
    uint8_t raw_strings;   // CDirectTestMode.raw_strings
    int expected;          // 1: leaves the direct path; 0: its object defines `defined`
    const char* defined;   // the symbols the object defines, separated by spaces
};

// Each case's status and symbols, and then a raw string literal's prefix, an "R" that ends an ordinary string and a
// raw string after `#define R` or `#define LR`, at each offset of a block of the skipped group's scan and of the lexer's
// windows. A window starts where 80 bytes are left, so the sources end in a comment of more.
static bool c_direct_test_raw_strings(const char* obj_path)
{
    static const CDirectRawCase cases[] = {
        { "#if 0\nR\"(\n#endif\nint y;\n#if 0\n)\"\n#endif\nint x;\n", 1, 1, NULL },
        { "#if 0\nR\"(\n#endif\nint y;\n#if 0\n)\"\n#endif\nint x;\n", 0, 0, "x y" },
        { "const char* s = R\"(x)\";\n", 1, 1, NULL },
        { "#define R\nconst char* s = R\"(x)\";\n", 0, 0, "s" },
        { "#define R\nconst char* s = R\"(x)\";\n", 1, 1, NULL },
        { "const char* s = LR\"(x)\";\n", 1, 1, NULL },
        { "const char* s = u8R\"(x)\";\n", 2, 1, NULL },
        { "#define S R\"(x)\"\nint y;\n", 1, 1, NULL },
        { "#if 0\nx = c ? \"R\" : \"W\";\n#endif\nint x;\n", 1, 0, "x" },
        { "const char* p = \"R\"; const char* q = \"BAR\";\n", 1, 0, "p q" },
        { "#if 0\nconst char* a = \"x\"; const char* b = \"R\";\n#endif\nint y;\n", 1, 0, "y" },
        { "#if 0\nprintf(\"%s\", \"ERROR\"); f(\"R\",(int)x);\n#endif\nint z;\n", 1, 0, "z" },
        { "#if 0\nchar c = 'R'; const char* d = \"\\\"R\\\"\";\n#endif\nint z;\n", 1, 0, "z" },
        { "#if 0\na = \"x\" R\"(y)\";\n#endif\nint z;\n", 1, 1, NULL },
        { "#if 0\na = xR\"(y)\";\n#endif\nint z;\n", 1, 0, "z" },
        { "#if 0\na = 1R\"(y)\";\n#endif\nint z;\n", 1, 0, "z" },
        { "#if 0\nLR\"(\n#endif\nint y;\n#if 0\n)\"\n#endif\nint x;\n", 1, 1, NULL },
        { "#if 0\nu8R\"(\n#endif\nint y;\n#if 0\n)\"\n#endif\nint x;\n", 1, 0, "x y" },
        { "#if 0\na = uR\"(y)\";\n#endif\nint z;\n", 1, 0, "z" },
        { "#if 0\na = uR\"(y)\";\n#endif\nint z;\n", 2, 1, NULL },
        { "#if 0\na = u8R\"(y)\";\n#endif\nint z;\n", 2, 1, NULL },
        { "#if 0\n/* R\"( */ int a;\n#endif\nint z;\n", 1, 0, "z" },
        { "#if 0\n// R\"(\n#endif\nint z;\n", 1, 0, "z" },
        { "#pragma message(\"/* look\")\nint x = 1;\n", 1, 1, NULL },
        { "#pragma foo \"/*\"\nint y = 2;\n/* */ int z = 3;\n", 1, 0, "y z" },
        { "#pragma foo '/*'\nint y = 2;\n", 0, 0, "y" },
        // (#3577: a #line's file name, which __FILE__ would take, leaves the direct path.)
        { "#line 5 \"a/*b.c\"\nint y = 2;\nint z = 3;\n", 0, 1, NULL },
        { "#pragma foo don't\nint y = 2;\n", 0, 1, NULL },
        { "#if 1\nint y = 2;\n#endif // it's\nint z = 3;\n", 0, 0, "y z" },
        { "#pragma foo R\"(x)\"\nint y = 2;\n", 1, 1, NULL },
        { "#pragma foo R\"(x)\"\nint y = 2;\n", 0, 0, "y" },
        { "#if 0\n#else // \"/*\"\nint y = 2;\n#endif\nint z = 3;\n", 0, 0, "y z" },
        { "#if 0\na = \xc3\xa9R\"(y)\";\n#endif\nint z;\n", 1, 0, "z" },
        { "#if 0\na = R'x'; /* c */\n#endif\nint z;\n", 1, 0, "z" },
        { "#define LR\nconst char* s = LR\"(x)\";\n", 1, 1, NULL },
        { "#define uR\nconst char* s = uR\"(x)\";\n", 1, 0, "s" },
        { "#define u8R\nconst char* s = u8R\"(x)\";\n", 1, 0, "s" },
        { "#define u8R\nconst char* s = u8R\"(x)\";\n", 2, 1, NULL },
        { "int R = 1;\nint LR = 2;\nint f(void) { return R + LR; }\n", 2, 0, "R LR f" },
        { "#pragma foo \"\\\"/*\"\nint y = 2;\n", 1, 0, "y" },
    };
    bool ok = true;
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(cases) / sizeof(cases[0])); i += 1)
    {
        const CDirectTestMode mode = { .raw_strings = cases[i].raw_strings };
        ok = c_direct_test_compile_source_with(cases[i].source, obj_path, cases[i].expected, NULL, 0, true, NULL, NULL, NULL, NULL, NULL, 0, mode);
        char names[64];
        snprintf(names, sizeof(names), "%s", cases[i].defined != NULL ? cases[i].defined : "");
        char* save = NULL;
        for (char* name = strtok_r(names, " ", &save); ok && name != NULL; name = strtok_r(NULL, " ", &save))
        {
            const CDirectTestSymbol sym = c_direct_test_symbol(obj_path, name);
            ok = sym.count == 1u && sym.section != SHN_UNDEF;
        }
        unlink(obj_path);
        if (!ok)
        {
            fprintf(stderr, "test-direct: raw strings' case %u, raw %u\n", i, (unsigned)cases[i].raw_strings);
        }
    }
    // A literal's line splice on a directive's line is a line: __LINE__ after it counts it, as it counts the lines of
    // directives that end at their newline.
    static const int32_t expected_line[] = { 3 };
    ok = ok && c_direct_test_compile_source_with("#pragma foo \"a\\\nb\"\nconst int line = __LINE__;\n", obj_path, 0, NULL, 0, false, NULL, NULL, NULL,
                                                 NULL, expected_line, sizeof(expected_line), (CDirectTestMode){ 0 });
    static const int32_t expected_directive_line[] = { 4 };
    ok = ok && c_direct_test_compile_source_with("#define X 1\n#ifdef X\n#endif\nconst int line = __LINE__;\n", obj_path, 0, NULL, 0, false, NULL, NULL,
                                                 NULL, NULL, expected_directive_line, sizeof(expected_directive_line), (CDirectTestMode){ 0 });
    // #3734: a condition's __LINE__ is its directive's line, in #if and in a skipped group's #elif, in a whole compile.
    static const int32_t expected_condition_line[] = { 9 };
    ok = ok && c_direct_test_compile_source_with("#if __LINE__ != 1\n#error\n#endif\n#if 0\n#elif __LINE__ == 5\n#else\n#error\n#endif\n"
                                                 "const int line = __LINE__;\n"
                                                 "/* ........................................................................................ */\n",
                                                 obj_path, 0, NULL, 0, false, NULL, NULL, NULL, NULL, expected_condition_line,
                                                 sizeof(expected_condition_line), (CDirectTestMode){ 0 });
    const CDirectTestMode raw = { .raw_strings = 1u };
    static const char tail[] = "/* ........................................................................................ */\n";
    for (uint32_t k = 0; ok && k < 140u; k += 1)
    {
        char source[512];
        snprintf(source, sizeof(source), "#if 0\n%*sR\"(\n#endif\nint y;\n#if 0\n)\"\n#endif\nint x;\n%s", (int)k, "", tail);
        ok = c_direct_test_compile_mode(source, obj_path, 1, NULL, NULL, raw);
        snprintf(source, sizeof(source), "#if 0\n%*sx = \"R\";\n#endif\nint z;\n%s", (int)k, "", tail);
        ok = ok && c_direct_test_compile_mode(source, obj_path, 0, NULL, NULL, raw);
        snprintf(source, sizeof(source), "#define R\n%*sconst char* s = R\"(x)\";\n%s", (int)k, "", tail);
        ok = ok && c_direct_test_compile_mode(source, obj_path, 1, NULL, NULL, raw);
        snprintf(source, sizeof(source), "#define LR\n%*sconst char* s = LR\"(x)\";\n%s", (int)k, "", tail);
        ok = ok && c_direct_test_compile_mode(source, obj_path, 1, NULL, NULL, raw);
        if (!ok)
        {
            fprintf(stderr, "test-direct: raw strings at offset %u\n", k);
        }
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// GNU's inline assembly of musl's two shapes (#3592)

typedef long (*CDirectTestAsm0)(void);
typedef long (*CDirectTestAsm1)(long);
typedef long (*CDirectTestAsm2)(long, long);
typedef long (*CDirectTestAsmPointer)(void*);

#if !__has_feature(memory_sanitizer)
// The object's code of `name`, at its place in a copy of its section that may run, or NULL when the object has no
// such function or relocates its section other than to one section's constants. `*mapping` and `*mapped` are the copy,
// for munmap. The copy starts 64 bytes into its pages: UndefinedBehaviorSanitizer's check of a call through a pointer
// reads the 8 bytes before the function. PC-relative references to another section's symbol (R_X86_64_PC32 against
// .rodata, as a conversion to unsigned long loads 2^63) are resolved in the copy, which holds that section after the
// code (#3659).
static const void* c_direct_test_code(const char* path, const char* name, void** mapping, size_t* mapped)
{
    const void* result = NULL;
    const CDirectTestSymbol sym = c_direct_test_symbol(path, name);
    FILE* file = sym.count == 1u && sym.type == STT_FUNC && sym.section != SHN_UNDEF ? fopen(path, "rb") : NULL;
    uint8_t* bytes = NULL;
    long size = 0;
    if (file != NULL && fseek(file, 0, SEEK_END) == 0 && (size = ftell(file)) > (long)sizeof(Elf64_Ehdr) && fseek(file, 0, SEEK_SET) == 0)
    {
        bytes = (uint8_t*)malloc((size_t)size);
        if (bytes != NULL && fread(bytes, 1, (size_t)size, file) != (size_t)size)
        {
            free(bytes);
            bytes = NULL;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    const Elf64_Ehdr* header = (const Elf64_Ehdr*)bytes;
    const bool headers = bytes != NULL && header->e_shoff + (uint64_t)header->e_shnum * sizeof(Elf64_Shdr) <= (uint64_t)size && sym.section < header->e_shnum;
    const Elf64_Shdr* table = headers ? (const Elf64_Shdr*)(bytes + header->e_shoff) : NULL;
    const Elf64_Shdr* relocations = NULL;
    uint32_t relocation_tables = 0;
    for (uint16_t i = 0; headers && i < header->e_shnum; i += 1)
    {
        if ((table[i].sh_type == SHT_RELA || table[i].sh_type == SHT_REL) && table[i].sh_info == sym.section && table[i].sh_size != 0)
        {
            relocations = table + i;
            relocation_tables += 1u;
        }
    }
    const Elf64_Shdr* section = headers ? table + sym.section : NULL;
    bool fits = section != NULL && section->sh_type == SHT_PROGBITS && section->sh_offset + section->sh_size <= (uint64_t)size &&
                sym.value + sym.size <= section->sh_size;
    // One table of R_X86_64_PC32 entries, each against the symbol of one other section with contents.
    const Elf64_Rela* entries = NULL;
    uint64_t entry_count = 0;
    uint16_t data_index = SHN_UNDEF;
    if (fits && relocation_tables != 0)
    {
        fits = relocation_tables == 1u && relocations->sh_type == SHT_RELA && relocations->sh_link < header->e_shnum &&
               relocations->sh_offset + relocations->sh_size <= (uint64_t)size;
        const Elf64_Shdr* symbols = fits ? table + relocations->sh_link : NULL;
        fits = fits && symbols->sh_offset + symbols->sh_size <= (uint64_t)size;
        entries = fits ? (const Elf64_Rela*)(bytes + relocations->sh_offset) : NULL;
        entry_count = fits ? relocations->sh_size / sizeof(Elf64_Rela) : 0u;
        for (uint64_t k = 0; fits && k < entry_count; k += 1)
        {
            const uint64_t index = ELF64_R_SYM(entries[k].r_info);
            const Elf64_Sym* target = (const Elf64_Sym*)(bytes + symbols->sh_offset) + index;
            fits = ELF64_R_TYPE(entries[k].r_info) == R_X86_64_PC32 && index < symbols->sh_size / sizeof(Elf64_Sym) &&
                   ELF64_ST_TYPE(target->st_info) == STT_SECTION && target->st_value == 0 && target->st_shndx != SHN_UNDEF &&
                   target->st_shndx != sym.section && target->st_shndx < header->e_shnum &&
                   (data_index == SHN_UNDEF || target->st_shndx == data_index) && entries[k].r_offset + 4u <= section->sh_size;
            data_index = fits ? target->st_shndx : data_index;
        }
    }
    const Elf64_Shdr* data = data_index != SHN_UNDEF ? table + data_index : NULL;
    fits = fits && (data == NULL || (data->sh_type == SHT_PROGBITS && data->sh_addralign <= 64u && data->sh_offset + data->sh_size <= (uint64_t)size));
    const uint64_t data_at = fits ? (64u + section->sh_size + 63u) & ~(uint64_t)63u : 0u;
    const uint64_t data_size = data != NULL ? data->sh_size : 0u;
    const size_t length = fits ? (size_t)((data_at + data_size + 4095u) & ~(uint64_t)4095u) : 0u;
    uint8_t* code = length != 0 ? (uint8_t*)mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) : (uint8_t*)MAP_FAILED;
    if (code != (uint8_t*)MAP_FAILED)
    {
        memcpy(code + 64, bytes + section->sh_offset, (size_t)section->sh_size);
        if (data != NULL)
        {
            memcpy(code + data_at, bytes + data->sh_offset, (size_t)data_size);
        }
        for (uint64_t k = 0; k < entry_count; k += 1)
        {
            // S + A - P: the section's copy, whose symbol's value is 0, plus the addend, from the field's place.
            const int32_t field = (int32_t)((int64_t)data_at + entries[k].r_addend - (int64_t)(64u + entries[k].r_offset));
            memcpy(code + 64 + entries[k].r_offset, &field, 4);
        }
        if (mprotect(code, length, PROT_READ | PROT_EXEC) == 0)
        {
            result = code + 64 + sym.value;
            *mapping = code;
            *mapped = length;
        }
        else
        {
            munmap(code, length);
        }
    }
    free(bytes);
    return result;
}
#endif

typedef long (*CDirectTestPointers3)(void*, void*, void*);

// Parenthesized pointer parameters (#3577), run: `int (*p)` a pointer and `int (*q)[3]` a pointer to three ints, where
// main's direct path made them an int and an int * (sizeof(p) 4, sizeof(*q) 4, q + 1 four bytes on, and q[1][2] its
// error); and a pointer to a two-dimensional array.
static bool c_direct_test_pointer_parameters(const char* obj_path)
{
    static const char source[] =
        "long t_sizes(int (*p), int (*q)[3], char (*r)[2][5]) { return (long)(sizeof(p) * 10000 + sizeof(*q) * 100 + sizeof(*r)); }\n"
        "long t_step(int (*q)[3]) { return (long)((char*)(q + 1) - (char*)q); }\n"
        "long t_read(int (*q)[3]) { return q[1][2]; }\n";
    bool ok = c_direct_test_compile_source_keep(source, obj_path, NULL, 0, NULL, NULL, NULL);
#if !__has_feature(memory_sanitizer)
    void* mappings[3] = { NULL, NULL, NULL };
    size_t mapped[3] = { 0, 0, 0 };
    const CDirectTestPointers3 sizes = (CDirectTestPointers3)(uintptr_t)(ok ? c_direct_test_code(obj_path, "t_sizes", mappings + 0, mapped + 0) : NULL);
    const CDirectTestAsmPointer step = (CDirectTestAsmPointer)(uintptr_t)(ok ? c_direct_test_code(obj_path, "t_step", mappings + 1, mapped + 1) : NULL);
    const CDirectTestAsmPointer read = (CDirectTestAsmPointer)(uintptr_t)(ok ? c_direct_test_code(obj_path, "t_read", mappings + 2, mapped + 2) : NULL);
    int rows[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };
    ok = ok && sizes != NULL && step != NULL && read != NULL;
    ok = ok && sizes(NULL, NULL, NULL) == 81210L && step(rows) == 12L && read(rows) == 6L;
    for (uint32_t i = 0; i < 3u; i += 1)
    {
        if (mappings[i] != NULL)
        {
            munmap(mappings[i], mapped[i]);
        }
    }
#endif
    unlink(obj_path);
    return ok;
}

// musl's shapes, run: syscall with no argument (getpid, whose number is an int), with two (munmap of a page and
// clock_gettime, given a pointer), and with six of which three are local register variables (mmap of the page), and
// the thread pointer against pthread_self's. Every other shape, operand,
// constraint, clobber or label leaves the direct path. The functions call nothing, so that their section runs where it
// is copied. MemorySanitizer can't see a result an uninstrumented function makes, so it only compiles them.
static bool c_direct_test_asm(const char* obj_path)
{
    static const char source[] =
        "long t_getpid(void)\n"
        "{\n"
        "    unsigned long ret;\n"
        "    __asm__ __volatile__ (\"syscall\" : \"=a\"(ret) : \"a\"(39) : \"rcx\", \"r11\", \"memory\");\n"
        "    return ret;\n"
        "}\n"
        "long t_mmap(long length)\n"
        "{\n"
        "    unsigned long ret;\n"
        "    register long r10 __asm__(\"r10\") = 0x22;\n"
        "    register long r8 __asm__(\"r8\") = -1;\n"
        "    register long r9 __asm__(\"r9\") = 0;\n"
        "    __asm__ __volatile__ (\"syscall\" : \"=a\"(ret) : \"a\"(9L), \"D\"(0L), \"S\"(length), \"d\"(3L), \"r\"(r10), \"r\"(r8), \"r\"(r9) : \"rcx\", \"r11\", \"memory\");\n"
        "    return ret;\n"
        "}\n"
        "long t_munmap(long address, long length)\n"
        "{\n"
        "    unsigned long ret;\n"
        "    __asm__ __volatile__ (\"syscall\" : \"=a\"(ret) : \"a\"(11L), \"D\"(address), \"S\"(length) : \"rcx\", \"r11\", \"memory\");\n"
        "    return ret;\n"
        "}\n"
        "long t_clock(void* ts)\n"
        "{\n"
        "    unsigned long ret;\n"
        "    __asm__ __volatile__ (\"syscall\" : \"=a\"(ret) : \"a\"(228L), \"D\"(1), \"S\"(ts) : \"rcx\", \"r11\", \"memory\", \"cc\");\n"
        "    return ret;\n"
        "}\n"
        "long t_tp(void)\n"
        "{\n"
        "    unsigned long tp;\n"
        "    __asm__ (\"mov %%fs:0,%0\" : \"=r\" (tp));\n"
        "    return tp;\n"
        "}\n";
    bool ok = c_direct_test_compile_source_keep(source, obj_path, NULL, 0, NULL, NULL, NULL);
#if !__has_feature(memory_sanitizer)
    void* mappings[5] = { NULL, NULL, NULL, NULL, NULL };
    size_t mapped[5] = { 0, 0, 0, 0, 0 };
    const CDirectTestAsm0 getpid_direct = (CDirectTestAsm0)(uintptr_t)(ok ? c_direct_test_code(obj_path, "t_getpid", mappings + 0, mapped + 0) : NULL);
    const CDirectTestAsm1 mmap_direct = (CDirectTestAsm1)(uintptr_t)(ok ? c_direct_test_code(obj_path, "t_mmap", mappings + 1, mapped + 1) : NULL);
    const CDirectTestAsm2 munmap_direct = (CDirectTestAsm2)(uintptr_t)(ok ? c_direct_test_code(obj_path, "t_munmap", mappings + 2, mapped + 2) : NULL);
    const CDirectTestAsm0 tp_direct = (CDirectTestAsm0)(uintptr_t)(ok ? c_direct_test_code(obj_path, "t_tp", mappings + 3, mapped + 3) : NULL);
    const CDirectTestAsmPointer clock_direct = (CDirectTestAsmPointer)(uintptr_t)(ok ? c_direct_test_code(obj_path, "t_clock", mappings + 4, mapped + 4) : NULL);
    ok = ok && getpid_direct != NULL && mmap_direct != NULL && munmap_direct != NULL && tp_direct != NULL && clock_direct != NULL;
    ok = ok && getpid_direct() == (long)getpid() && tp_direct() == (long)(uintptr_t)pthread_self();
    struct timespec now = { .tv_sec = -1, .tv_nsec = -1 };
    ok = ok && clock_direct(&now) == 0 && now.tv_sec >= 0 && now.tv_nsec >= 0 && now.tv_nsec < 1000000000L;
    const long page = ok ? mmap_direct(4096) : -1;
    ok = ok && (unsigned long)page < (unsigned long)-4095L;
    if (ok)
    {
        *(volatile char*)(uintptr_t)page = 1;
        ok = munmap_direct(page, 4096) == 0;
    }
    for (uint32_t i = 0; i < 5u; i += 1)
    {
        if (mappings[i] != NULL)
        {
            munmap(mappings[i], mapped[i]);
        }
    }
#endif
    unlink(obj_path);
    static const char* const leaves[] = {
        "void f(void) { __asm__(\"nop\"); }\n",
        "void f(void) { __asm__ volatile (\"sys\" \"call\" : : : \"memory\"); }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=r\"(r) : \"a\"(39L) : \"rcx\", \"r11\"); return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"D\"(1L) : \"rcx\", \"r11\"); return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L), \"b\"(1L) : \"rcx\", \"r11\"); return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L), \"D\"(1L), \"D\"(2L) : \"rcx\", \"r11\"); return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L) : \"rbx\"); return r; }\n",
        "long f(long x) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L), \"r\"(x)); return r; }\n",
        "long f(void) { unsigned long r; register long b __asm__(\"rbx\") = 1; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L), \"r\"(b)); return r; }\n",
        "long f(void) { unsigned long r; register int i __asm__(\"r10\") = 1; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L), \"r\"(i)); return r; }\n",
        "long f(void) { unsigned long r; long m; __asm__ volatile (\"syscall\" : \"=a\"(r), \"=m\"(m) : \"a\"(39L)); return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" : [out] \"=a\"(r) : \"a\"(39L)); return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(1.5)); return r; }\n",
        "long f(void) { unsigned long t; __asm__ (\"mov %%fs:0,%0\" : \"=r\"(t) : \"a\"(1L)); return t; }\n",
        "long f(void) { int t; __asm__ (\"mov %%fs:0,%0\" : \"=r\"(t)); return t; }\n",
        "long f(void) { static long s __asm__(\"r10\"); return s; }\n",
        "long f(void) { long l __asm__(\"r10\") = 1; return l; }\n",
        "long f(void) { for (register long i __asm__(\"r10\") = 0; i < 2; i++) {} return 0; }\n",
        "void f(void) { __asm__ goto (\"jmp %l0\" : : : : done); done: return; }\n",
        "long g(long);\nlong f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L), \"D\"(g)(1)); return r; }\n",
        "long f(void) { const unsigned long r = 0; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L)); return r; }\n",
        "long f(void) { unsigned long r; register long c __asm__(\"rcx\") = 1; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L), \"r\"(c) : \"rcx\"); return r; }\n",
        "long f(void) { unsigned long r; register long c __asm__(\"r11\") = 1; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L), \"r\"(c) : \"memory\", \"r11\"); return r; }\n",
        "long f(void)\n"
        "{\n"
        "    unsigned long r;\n"
        "    register long a __asm__(\"r10\") = 0;\n"
        "    register long b __asm__(\"r8\") = 0;\n"
        "    register long c __asm__(\"r9\") = 0;\n"
        "    register long d __asm__(\"r11\") = 0;\n"
        "    __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L), \"D\"(0L), \"S\"(0L), \"d\"(0L), \"r\"(a), \"r\"(b), \"r\"(c), \"r\"(d));\n"
        "    return r;\n"
        "}\n",
        "long f(void) { unsigned long r; __asm__ volatile (u8\"syscall\" : \"=a\"(r) : \"a\"(39L)); return r; }\n",
        "unsigned long g;\nlong f(void) { __asm__ volatile (\"syscall\" : \"=a\"(g) : \"a\"(39L)); return g; }\n",
        "long f(void) { double d; __asm__ (\"mov %%fs:0,%0\" : \"=r\"(d)); return (long)d; }\n",
        "long f(void) { unsigned long t; __asm__ (\"mov %%fs:0,%0\" : \"=m\"(t)); return t; }\n",
        "long f(void) { unsigned long t = 0; __asm__ (\"mov %%fs:0,%0\" : \"+r\"(t)); return t; }\n",
        "extern long g __asm__(\"r10\");\nlong f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L), \"r\"(g)); return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\" - 39L)); return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L ; ); return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r : : \"a\"(39L)); return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"((__int128)39)); return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" , \"=a\"(r) : \"a\"(39L)); return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L)) r; return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L)); return r; }\n",
        "long f(void) { typedef long T __asm__(\"r10\"); return 0; }\n",
        "long f(void) { extern long e __asm__(\"r10\"); return e; }\n",
        "long f(void) { long g(void) __asm__(\"r10\"); return g(); }\n",
        "long f(void) { register double d __asm__(\"r10\") = 1; return (long)d; }\n",
        "long f(void) { unsigned long r; register long x __asm__(\"r1\") = 0; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L), \"r\"(x)); return r; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"sys\" : \"=a\"(r) : \"a\"(39L)); return r; }\n",
        "long f(void) { register int i __asm__(\"r10\") = 1; return i; }\n",
        "long f(void) { register long x __asm__(\"r1\") = 0; return x; }\n",
        "long f(void) { unsigned long r; __asm__ volatile (\"syscall\" : \"=a\"(r) : \"a\"(39L) ]; return r; }\n",
    };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(leaves) / sizeof(leaves[0])); i += 1)
    {
        ok = c_direct_test_compile_source(leaves[i], obj_path, 1, NULL, NULL);
        if (!ok)
        {
            fprintf(stderr, "test-direct: an asm case the direct path took: %s", leaves[i]);
        }
    }
    return ok;
}

// musl's atomics (arch/x86_64/atomic_arch.h, #3592's step 6c), compiled by the direct path and run in this process (not
// under MSan, as the asm test): each shape on values a 32-bit operation and a 64-bit one would tell apart, and the shapes
// that still leave.
typedef int (*CDirectTestCas)(volatile int*, int, int);
typedef void* (*CDirectTestCasPointer)(volatile void*, void*, void*);
typedef int (*CDirectTestUpdate)(volatile int*, int);
typedef void (*CDirectTestUpdateVoid)(volatile int*, int);
typedef void (*CDirectTestUpdate64)(volatile unsigned long*, unsigned long);
typedef void (*CDirectTestStep)(volatile int*);
typedef int (*CDirectTestBits)(unsigned long);
typedef long (*CDirectTestLong)(long);
typedef void (*CDirectTestVoid)(void);
typedef void (*CDirectTestPointerVoid)(void*);

static bool c_direct_test_atomics(const char* obj_path)
{
    static const char source[] =
        "int t_cas(volatile int *p, int t, int s)\n"
        "{\n"
        "    __asm__ __volatile__ (\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*p) : \"a\"(t), \"r\"(s) : \"memory\");\n"
        "    return t;\n"
        "}\n"
        "void *t_cas_p(volatile void *p, void *t, void *s)\n"
        "{\n"
        "    __asm__( \"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*(void *volatile *)p) : \"a\"(t), \"r\"(s) : \"memory\" );\n"
        "    return t;\n"
        "}\n"
        "int t_swap(volatile int *p, int v)\n"
        "{\n"
        "    __asm__ __volatile__(\"xchg %0, %1\" : \"=r\"(v), \"=m\"(*p) : \"0\"(v) : \"memory\");\n"
        "    return v;\n"
        "}\n"
        "int t_fetch_add(volatile int *p, int v)\n"
        "{\n"
        "    __asm__ __volatile__(\"lock ; xadd %0, %1\" : \"=r\"(v), \"=m\"(*p) : \"0\"(v) : \"memory\");\n"
        "    return v;\n"
        "}\n"
        "void t_and(volatile int *p, int v) { __asm__ __volatile__(\"lock ; and %1, %0\" : \"=m\"(*p) : \"r\"(v) : \"memory\"); }\n"
        "void t_or(volatile int *p, int v) { __asm__ __volatile__(\"lock ; or %1, %0\" : \"=m\"(*p) : \"r\"(v) : \"memory\"); }\n"
        "void t_and_64(volatile unsigned long *p, unsigned long v) { __asm__ __volatile(\"lock ; and %1, %0\" : \"=m\"(*p) : \"r\"(v) : \"memory\"); }\n"
        "void t_or_64(volatile unsigned long *p, unsigned long v) { __asm__ __volatile__(\"lock ; or %1, %0\" : \"=m\"(*p) : \"r\"(v) : \"memory\"); }\n"
        "void t_inc(volatile int *p) { __asm__ __volatile__(\"lock ; incl %0\" : \"=m\"(*p) : \"m\"(*p) : \"memory\"); }\n"
        "void t_dec(volatile int *p) { __asm__ __volatile__(\"lock ; decl %0\" : \"=m\"(*p) : \"m\"(*p) : \"memory\"); }\n"
        "void t_store(volatile int *p, int x) { __asm__ __volatile__(\"mov %1, %0 ; lock ; orl $0,(%%rsp)\" : \"=m\"(*p) : \"r\"(x) : \"memory\"); }\n"
        "void t_barrier(void) { __asm__ __volatile__( \"\" : : : \"memory\" ); }\n"
        "void t_spin(void) { __asm__ __volatile__( \"pause\" : : : \"memory\" ); }\n"
        "void t_crash(void) { __asm__ __volatile__( \"hlt\" : : : \"memory\" ); }\n"
        "int t_ctz_64(unsigned long x) { __asm__( \"bsf %1,%0\" : \"=r\"(x) : \"r\"(x) ); return x; }\n"
        "int t_clz_64(unsigned long x) { __asm__( \"bsr %1,%0 ; xor $63,%0\" : \"=r\"(x) : \"r\"(x) ); return x; }\n"
        "void t_keep(void *d) { __asm__ __volatile__ (\"\" : : \"r\"(d) : \"memory\"); }\n"
        "long t_through(long s) { __asm__ ( \"\" : \"+r\"(s) : : \"memory\" ); return s; }\n"
        "int t_cas_twice(volatile int *p, int t, int s)\n"
        "{\n"
        "    __asm__ __volatile__ (\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*p) : \"a\"(t), \"r\"(s) : \"memory\");\n"
        "    __asm__ __volatile__ (\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*p) : \"a\"(t), \"r\"(s) : \"memory\");\n"
        "    return t;\n"
        "}\n";
    bool ok = c_direct_test_compile_source_keep(source, obj_path, NULL, 0, NULL, NULL, NULL);
    if (!ok)
    {
        fprintf(stderr, "test-direct: musl's atomics left the direct path\n");
    }
#if !__has_feature(memory_sanitizer)
    static const char* const names[] = {
        "t_cas", "t_cas_p", "t_swap", "t_fetch_add", "t_and", "t_or", "t_and_64", "t_or_64", "t_inc", "t_dec",
        "t_store", "t_barrier", "t_spin", "t_ctz_64", "t_clz_64", "t_keep", "t_through", "t_crash", "t_cas_twice",
    };
    enum { count = sizeof(names) / sizeof(names[0]) };
    void* mappings[count] = { 0 };
    size_t mapped[count] = { 0 };
    const void* code[count] = { 0 };
    for (uint32_t i = 0; ok && i < (uint32_t)count; i += 1)
    {
        code[i] = c_direct_test_code(obj_path, names[i], mappings + i, mapped + i);
        ok = code[i] != NULL;
    }
    if (ok)
    {
        int x = 5;
        ok = ((CDirectTestCas)(uintptr_t)code[0])(&x, 5, 7) == 5 && x == 7 && ((CDirectTestCas)(uintptr_t)code[0])(&x, 5, 9) == 7 && x == 7;
        int a = 0;
        int b = 0;
        int c = 0;
        void* volatile q = &a;
        ok = ok && ((CDirectTestCasPointer)(uintptr_t)code[1])(&q, &a, &b) == &a && q == &b;
        ok = ok && ((CDirectTestCasPointer)(uintptr_t)code[1])(&q, &a, &c) == &b && q == &b;
        int y = 3;
        ok = ok && ((CDirectTestUpdate)(uintptr_t)code[2])(&y, 8) == 3 && y == 8;
        ok = ok && ((CDirectTestUpdate)(uintptr_t)code[3])(&y, 5) == 8 && y == 13;
        ((CDirectTestUpdateVoid)(uintptr_t)code[4])(&y, 6);
        ok = ok && y == 4;
        ((CDirectTestUpdateVoid)(uintptr_t)code[5])(&y, 3);
        ok = ok && y == 7;
        // The 64-bit forms reach the high half; the 32-bit ones leave the word after them alone.
        volatile unsigned long z = UINT64_C(0xf0f0f0f0f0f0f0f0);
        ((CDirectTestUpdate64)(uintptr_t)code[6])(&z, UINT64_C(0xff00ff00ff00ff00));
        ok = ok && z == UINT64_C(0xf000f000f000f000);
        ((CDirectTestUpdate64)(uintptr_t)code[7])(&z, UINT64_C(0x0100000000000001));
        ok = ok && z == UINT64_C(0xf100f000f000f001);
        volatile int pair[2] = { 7, 100 };
        ((CDirectTestStep)(uintptr_t)code[8])(pair);
        ok = ok && pair[0] == 8 && pair[1] == 100;
        ((CDirectTestStep)(uintptr_t)code[9])(pair);
        ((CDirectTestStep)(uintptr_t)code[9])(pair);
        ok = ok && pair[0] == 6 && pair[1] == 100;
        ((CDirectTestUpdateVoid)(uintptr_t)code[10])(pair, -42);
        ok = ok && pair[0] == -42 && pair[1] == 100;
        ((CDirectTestVoid)(uintptr_t)code[11])();
        ((CDirectTestVoid)(uintptr_t)code[12])();
        // bsf and bsr on values with bits at both ends, which tell the two apart and a 32-bit operation from a 64-bit one.
        ok = ok && ((CDirectTestBits)(uintptr_t)code[13])(UINT64_C(0x0100000000000080)) == 7 && ((CDirectTestBits)(uintptr_t)code[13])(UINT64_C(0x0300000000000000)) == 56;
        ok = ok && ((CDirectTestBits)(uintptr_t)code[14])(1u) == 63 && ((CDirectTestBits)(uintptr_t)code[14])(UINT64_C(0x00000100000000ff)) == 23;
        // A register output stored at its own size: the pointer beside it is read again.
        int w = 5;
        ok = ok && ((CDirectTestCas)(uintptr_t)code[18])(&w, 5, 7) == 7 && w == 7;
        ((CDirectTestPointerVoid)(uintptr_t)code[15])(&y);
        ok = ok && y == 7 && ((CDirectTestLong)(uintptr_t)code[16])(-123456789012L) == -123456789012L;
        // The locks, which a single thread can't tell, by the instructions' bytes; and hlt, which faults outside the kernel
        // and isn't run.
        static const struct
        {
            uint8_t function;
            uint8_t length;
            uint8_t bytes[6];
        } instructions[] = {
            { 0, 4, { 0xf0, 0x0f, 0xb1, 0x0a } },
            { 1, 5, { 0xf0, 0x48, 0x0f, 0xb1, 0x0a } },
            { 2, 2, { 0x87, 0x02 } },
            { 3, 4, { 0xf0, 0x0f, 0xc1, 0x02 } },
            { 4, 3, { 0xf0, 0x21, 0x02 } },
            { 5, 3, { 0xf0, 0x09, 0x02 } },
            { 6, 4, { 0xf0, 0x48, 0x21, 0x02 } },
            { 7, 4, { 0xf0, 0x48, 0x09, 0x02 } },
            { 8, 3, { 0xf0, 0xff, 0x02 } },
            { 9, 3, { 0xf0, 0xff, 0x0a } },
            { 10, 6, { 0x89, 0x02, 0xf0, 0x83, 0x0c, 0x24 } },
            { 12, 2, { 0xf3, 0x90 } },
            { 17, 1, { 0xf4 } },
        };
        for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(instructions) / sizeof(instructions[0])); i += 1)
        {
            const uint8_t* const bytes = (const uint8_t*)code[instructions[i].function];
            bool found = false;
            for (uint32_t at = 0; !found && at + instructions[i].length <= 128u; at += 1)
            {
                found = memcmp(bytes + at, instructions[i].bytes, instructions[i].length) == 0;
            }
            ok = found;
        }
        if (!ok)
        {
            fprintf(stderr, "test-direct: musl's atomics ran wrong\n");
        }
    }
    for (uint32_t i = 0; i < (uint32_t)count; i += 1)
    {
        if (mappings[i] != NULL)
        {
            munmap(mappings[i], mapped[i]);
        }
    }
#endif
    unlink(obj_path);
    // What leaves: another constraint or operand, a memory operand that isn't `*p` of a pointer local, sizes that differ,
    // an operand too many or too few, a clobber besides memory, and anything after the operands.
    static const char* const leaves[] = {
        "int f(volatile int *p, int t, int s) { __asm__ (\"lock ; cmpxchg %3, %1\" : \"=r\"(t), \"=m\"(*p) : \"a\"(t), \"r\"(s) : \"memory\"); return t; }\n",
        "int f(volatile int *p, int t, int s) { __asm__ (\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*p) : \"r\"(t), \"r\"(s) : \"memory\"); return t; }\n",
        "int f(volatile int *p, int t, int s) { __asm__ (\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*p) : \"a\"(t), \"r\"(s)); return t; }\n",
        "int f(volatile int *p, int t, int s) { __asm__ (\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(p[1]) : \"a\"(t), \"r\"(s) : \"memory\"); return t; }\n",
        "int f(volatile int *p, long t, long s) { __asm__ (\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*p) : \"a\"(t), \"r\"(s) : \"memory\"); return t; }\n",
        "volatile int *g;\nint f(int t, int s) { __asm__ (\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*g) : \"a\"(t), \"r\"(s) : \"memory\"); return t; }\n",
        "int f(volatile int *p, int t, int s) { __asm__ (\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*p) : \"a\"(t), \"r\"(s) : \"memory\", \"cc\"); return t; }\n",
        "int f(volatile int *p, int t, int s) { __asm__ (\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*p) : \"a\"(t), \"r\"(s), \"r\"(s) : \"memory\"); return t; }\n",
        "int f(volatile int *p, int v) { __asm__ (\"xchg %0, %1\" : \"=r\"(v), \"=m\"(*p) : \"r\"(v) : \"memory\"); return v; }\n",
        "int f(volatile short *p, short v) { __asm__ (\"xchg %0, %1\" : \"=r\"(v), \"=m\"(*p) : \"0\"(v) : \"memory\"); return v; }\n",
        "int f(volatile int *p, int v) { __asm__ (\"lock ; xadd %0, %1\" : \"=m\"(*p), \"=r\"(v) : \"0\"(v) : \"memory\"); return v; }\n",
        "void f(volatile int *p, long v) { __asm__ (\"lock ; and %1, %0\" : \"=m\"(*p) : \"r\"(v) : \"memory\"); }\n",
        "void f(volatile int *p, volatile int *q) { __asm__ (\"lock ; incl %0\" : \"=m\"(*p) : \"m\"(*q) : \"memory\"); }\n",
        "void f(volatile int *p, int x) { __asm__ (\"mov %1, %0 ; lock ; orl $0,(%%rsp)\" : \"=m\"(*p) : \"a\"(x) : \"memory\"); }\n",
        "void f(int x) { __asm__ (\"\" : \"=r\"(x)); }\n",
        "void f(void) { __asm__ (\"pause\" : : \"r\"(1)); }\n",
        "int f(unsigned long x) { __asm__ (\"bsf %1,%0\" : \"=r\"(x) : \"r\"(x) : \"memory\"); return x; }\n",
        "int f(unsigned long x) { int r; __asm__ (\"bsf %1,%0\" : \"=r\"(r) : \"r\"(x)); return r; }\n",
        "int f(double x) { __asm__ (\"bsf %1,%0\" : \"=r\"(x) : \"r\"(x)); return x; }\n",
        "void f(volatile int *p) { __asm__ (\"lock ; incl %0\" : \"=m\"(*p) : \"m\"(*p) : \"memory\") p; }\n",
        "void f(volatile int *p) { __asm__ (\"lock ; incl %0\" : \"=m\"(*(p)) : \"m\"(*p) : \"memory\"); }\n",
        "void f(void) { __asm__ (\"lock ; cmpxchg8b %0\" : : : \"memory\"); }\n",
        "void f(volatile int *p) { __asm__ (\"lock ; incl %0\" : \"=m\"(p) : \"m\"(p) : \"memory\"); }\n",
        "void f(volatile int *p) { __asm__ (\"lock ; incl %0\" : \"=m\"(*(long)p) : \"m\"(*(long)p) : \"memory\"); }\n",
        "int f(volatile int *p, int s) { const int t = 5; __asm__ (\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*p) : \"a\"(5), \"r\"(s) : \"memory\"); return t; }\n",
        "long f(volatile long *p, double t, long s) { __asm__ (\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*p) : \"a\"(s), \"r\"(s) : \"memory\"); return s; }\n",
        "void f(volatile long *p) { __asm__ (\"lock ; and %1, %0\" : \"=m\"(*p) : \"r\"(1.5) : \"memory\"); }\n",
        "int f(volatile int *p, int t, long s) { __asm__ (\"lock ; cmpxchg %3, %1\" : \"=a\"(t), \"=m\"(*p) : \"a\"(t), \"r\"(s) : \"memory\"); return t; }\n",
    };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(leaves) / sizeof(leaves[0])); i += 1)
    {
        ok = c_direct_test_compile_source(leaves[i], obj_path, 1, NULL, NULL);
        if (!ok)
        {
            fprintf(stderr, "test-direct: an atomic asm case the direct path took: %s", leaves[i]);
        }
    }
    return ok;
}

// HUGE_VAL (#3592): glibc's math.h writes it __builtin_huge_val(), an infinity as __builtin_inf() is, in code and in a
// static initializer; Lua's math and string libraries use it. The constants in .rodata: +inf as a double, the table's
// +inf and -inf, and +inf as a float.
static bool c_direct_test_huge_val(const char* obj_path)
{
    static const char source[] =
        "double t_huge(void) { return __builtin_huge_val(); }\n"
        "static const double table[2] = { __builtin_huge_val(), -__builtin_huge_val() };\n"
        "double t_table(int i) { return table[i]; }\n"
        "float t_hugef(void) { return __builtin_huge_valf(); }\n";
    static const uint8_t rodata[28] = {
        0, 0, 0, 0, 0, 0, 0xf0, 0x7f, 0, 0, 0, 0, 0, 0, 0xf0, 0x7f, 0, 0, 0, 0, 0, 0, 0xf0, 0xff, 0, 0, 0x80, 0x7f,
    };
    const bool ok = c_direct_test_compile_source_with(source, obj_path, 0, NULL, 0, false, NULL, NULL, NULL, NULL, rodata, sizeof(rodata),
                                                      (CDirectTestMode){ 0 });
    if (!ok)
    {
        fprintf(stderr, "test-direct: HUGE_VAL left the direct path or isn't an infinity\n");
    }
    return ok;
}

typedef int (*CDirectTestNone)(void);

// The object file at `path` whole, malloc'd, its size into *size; NULL if it can't be read.
static uint8_t* c_direct_test_file(const char* path, size_t* size)
{
    FILE* file = fopen(path, "rb");
    uint8_t* bytes = NULL;
    long length = 0;
    if (file != NULL && fseek(file, 0, SEEK_END) == 0 && (length = ftell(file)) > (long)sizeof(Elf64_Ehdr) && fseek(file, 0, SEEK_SET) == 0)
    {
        bytes = (uint8_t*)malloc((size_t)length);
        if (bytes != NULL && fread(bytes, 1, (size_t)length, file) != (size_t)length)
        {
            free(bytes);
            bytes = NULL;
        }
    }
    if (file != NULL)
    {
        fclose(file);
    }
    *size = bytes != NULL ? (size_t)length : 0u;
    return bytes;
}

// The bytes of the section named `name` in an object's bytes, their count into *size; NULL without one.
static const uint8_t* c_direct_test_section(const uint8_t* bytes, size_t size, const char* name, size_t* section_size)
{
    const uint8_t* result = NULL;
    *section_size = 0;
    const Elf64_Ehdr* header = (const Elf64_Ehdr*)bytes;
    const bool sections = bytes != NULL && header->e_shoff + (uint64_t)header->e_shnum * sizeof(Elf64_Shdr) <= (uint64_t)size && header->e_shstrndx < header->e_shnum;
    const Elf64_Shdr* table = sections ? (const Elf64_Shdr*)(bytes + header->e_shoff) : NULL;
    for (uint16_t i = 0; sections && i < header->e_shnum && result == NULL; i += 1)
    {
        const uint64_t at = table[header->e_shstrndx].sh_offset + table[i].sh_name;
        if (at + strlen(name) + 1u <= (uint64_t)size && strcmp((const char*)bytes + at, name) == 0 && table[i].sh_offset + table[i].sh_size <= (uint64_t)size)
        {
            result = bytes + table[i].sh_offset;
            *section_size = (size_t)table[i].sh_size;
        }
    }
    return result;
}

// __PRETTY_FUNCTION__ is the function's signature in C as clang prints it (#3618, #3592). The 32 strings are clang
// 23's for the definitions in `source`, which the full pipeline prints alike; the lengths run in this process. A
// definition the printer doesn't take, or that clang and the full pipeline print differently (a parenthesized name, `()`
// after a declaration, a parameter's redundant parentheses), leaves. __func__ and __FUNCTION__ are the name.
static bool c_direct_test_pretty_function(const char* obj_path)
{
    static const char source[] =
        "typedef struct Q Qrf;\n"
        "typedef unsigned long long u64;\n"
        "typedef int (*cb_t)(void*, int);\n"
        "typedef int fn_t(int);\n"
        "typedef __builtin_va_list va_list;\n"
        "struct S { int a; };\n"
        "union U { int a; };\n"
        "enum E { E0 };\n"
        "const char *names[33];\n"
        "void p01(int a) { names[1] = __PRETTY_FUNCTION__; }\n"
        "void p02(Qrf *p, const char *z, int a[10], unsigned long n) { names[2] = __PRETTY_FUNCTION__; }\n"
        "int p03(void) { names[3] = __PRETTY_FUNCTION__; return 0; }\n"
        "int p04() { names[4] = __PRETTY_FUNCTION__; return 0; }\n"
        "void p05(int n, ...) { names[5] = __PRETTY_FUNCTION__; }\n"
        "int (*p06(int x))(int) { names[6] = __PRETTY_FUNCTION__; return 0; }\n"
        "void p07(const volatile int *p, int *restrict q, int *const r, char **argv, void *v, const void *cv) { names[7] = __PRETTY_FUNCTION__; }\n"
        "const int p08(void) { names[8] = __PRETTY_FUNCTION__; return 0; }\n"
        "const char *const p09(void) { names[9] = __PRETTY_FUNCTION__; return 0; }\n"
        "void (*p10(int sig, void (*func)(int)))(int) { names[10] = __PRETTY_FUNCTION__; return 0; }\n"
        "int (*p11(void))[3] { names[11] = __PRETTY_FUNCTION__; return 0; }\n"
        "void p12(fn_t g, int x[const 3], int y[static restrict 2], char z[][2][3]) { names[12] = __PRETTY_FUNCTION__; }\n"
        "static int p13(int x __attribute__((unused)), unsigned char c, long int l, int long m, unsigned u, signed s, short int si,\n"
        "               long long int lli, unsigned long long ull) { names[13] = __PRETTY_FUNCTION__; return 0; }\n"
        // (#3577: named, as the full pipeline wants a definition's parameters before C23; the names aren't printed.)
        "void p14(void (*f)(void), int (*g)(), char (*h)[]) { names[14] = __PRETTY_FUNCTION__; }\n"
        "void p15(va_list ap) { names[15] = __PRETTY_FUNCTION__; }\n"
        "void p16(__builtin_va_list ap) { names[16] = __PRETTY_FUNCTION__; }\n"
        "void p17(va_list *ap) { names[17] = __PRETTY_FUNCTION__; }\n"
        "_Bool p18(_Bool b) { names[18] = __PRETTY_FUNCTION__; return b; }\n"
        "void p19(signed char a, char b, unsigned char c, short d, unsigned short e) { names[19] = __PRETTY_FUNCTION__; }\n"
        "void p20(enum E e, union U *u, struct S s) { names[20] = __PRETTY_FUNCTION__; }\n"
        "void p21(const Qrf *p, Qrf const *q, Qrf *const r) { names[21] = __PRETTY_FUNCTION__; }\n"
        "char *(*p22(int a))[4] { names[22] = __PRETTY_FUNCTION__; return 0; }\n"
        "void p23(int (*fp)(int (*)(int), char *)) { names[23] = __PRETTY_FUNCTION__; }\n"
        "void p24(int *(*arr)[5]) { names[24] = __PRETTY_FUNCTION__; }\n"
        "void p25(char x[], const char y[], char *z[]) { names[25] = __PRETTY_FUNCTION__; }\n"
        "void p26(int a[0x10], int b[2u]) { names[26] = __PRETTY_FUNCTION__; }\n"
        "u64 *p27(cb_t cb) { names[27] = __PRETTY_FUNCTION__; return 0; }\n"
        "void p28(int (* const p)(void)) { names[28] = __PRETTY_FUNCTION__; }\n"
        "void p29(__int128 a, unsigned __int128 b) { names[29] = __PRETTY_FUNCTION__; }\n"
        "static __inline__ float p30(float a, double b) { names[30] = __PRETTY_FUNCTION__; return a; }\n"
        "int use(void) { return p13(0, 0, 0, 0, 0, 0, 0, 0, 0) + (int)p30(0, 0); }\n"
        "void p31(int (*fp)(int, ...), int n, ...) { names[31] = __PRETTY_FUNCTION__; }\n"
        "void p32(const char *const *volatile pp, int *restrict *q) { names[32] = __PRETTY_FUNCTION__; }\n";
    static const char* const expected[] = {
        "void p01(int)",
        "void p02(Qrf *, const char *, int *, unsigned long)",
        "int p03(void)",
        "int p04()",
        "void p05(int, ...)",
        "int (*p06(int))(int)",
        "void p07(const volatile int *, int *restrict, int *const, char **, void *, const void *)",
        "const int p08(void)",
        "const char *const p09(void)",
        "void (*p10(int, void (*)(int)))(int)",
        "int (*p11(void))[3]",
        "void p12(fn_t *, int *const, int *restrict, char (*)[2][3])",
        "int p13(int, unsigned char, long, long, unsigned int, int, short, long long, unsigned long long)",
        "void p14(void (*)(void), int (*)(), char (*)[])",
        "void p15(struct __va_list_tag *)",
        "void p16(struct __va_list_tag *)",
        "void p17(va_list *)",
        "_Bool p18(_Bool)",
        "void p19(signed char, char, unsigned char, short, unsigned short)",
        "void p20(enum E, union U *, struct S)",
        "void p21(const Qrf *, const Qrf *, Qrf *const)",
        "char *(*p22(int))[4]",
        "void p23(int (*)(int (*)(int), char *))",
        "void p24(int *(*)[5])",
        "void p25(char *, const char *, char **)",
        "void p26(int *, int *)",
        "u64 *p27(cb_t)",
        "void p28(int (*const)(void))",
        "void p29(__int128, unsigned __int128)",
        "float p30(float, double)",
        "void p31(int (*)(int, ...), int, ...)",
        "void p32(const char *const *volatile, int *restrict *)",
    };
    bool printed = c_direct_test_compile_source_keep(source, obj_path, NULL, 0, NULL, NULL, NULL);
    size_t size = 0;
    uint8_t* bytes = printed ? c_direct_test_file(obj_path, &size) : NULL;
    size_t strings_size = 0;
    const uint8_t* strings = c_direct_test_section(bytes, size, ".rodata.str1.1", &strings_size);
    // Each string, NUL-terminated, and nothing else.
    size_t total = 0;
    for (uint32_t i = 0; printed && i < (uint32_t)(sizeof(expected) / sizeof(expected[0])); i += 1)
    {
        const size_t length = strlen(expected[i]) + 1u;
        bool found = false;
        for (size_t at = 0; strings != NULL && !found && at + length <= strings_size; at += strlen((const char*)strings + at) + 1u)
        {
            found = memcmp(strings + at, expected[i], length) == 0;
        }
        printed = found;
        total += length;
        if (!found)
        {
            fprintf(stderr, "test-direct: __PRETTY_FUNCTION__ isn't \"%s\"\n", expected[i]);
        }
    }
    printed = printed && total == strings_size;
    free(bytes);
    unlink(obj_path);

    // The lengths, run: sizeof takes the string's.
    static const char lengths[] =
        "typedef struct Q Qrf;\n"
        "int t_short(void) { return (int)sizeof(__PRETTY_FUNCTION__); }\n"
        "int t_typed(Qrf *p, int a[3]) { return (int)sizeof(__PRETTY_FUNCTION__); }\n"
        "#define WHERE __PRETTY_FUNCTION__\n"
        "int t_macro(int x) { return (int)sizeof(WHERE) + x * 0; }\n"
        "int t_dead(int x) { return 1 ? (int)sizeof(__func__) : (int)sizeof(__PRETTY_FUNCTION__); }\n"
        "int t_func(void) { return (int)sizeof(__func__); }\n"
        "int t_function(void) { return (int)sizeof(__FUNCTION__); }\n"
        "typedef int T;\n"
        "int t_shadowed(T x) { int T = 3; return (int)sizeof(__PRETTY_FUNCTION__) + T * 0 + x * 0; }\n"
        "int t_empty() { return (int)sizeof(__PRETTY_FUNCTION__); }\n"
        "int t_bool(_Bool b) { return (int)sizeof(__PRETTY_FUNCTION__) + b * 0; }\n";
    // "int t_short(void)", "int t_typed(Qrf *, int *)", "int t_macro(int)", the names, "int t_shadowed(T)" (the
    // typedef, which a local shadows in the body), and in C17 and C23 "int t_empty()" and "int t_empty(void)", "int
    // t_bool(_Bool)" and "int t_bool(bool)".
    bool measured = true;
    for (uint32_t c23 = 0; measured && c23 < 2u; c23 += 1)
    {
        measured = c_direct_test_compile_source_with(lengths, obj_path, 0, NULL, 0, true, NULL, NULL, NULL, NULL, NULL, 0, (CDirectTestMode){ .c23 = c23 != 0 });
#if !__has_feature(memory_sanitizer)
        static const int sizes[2][9] = { { 18, 26, 17, 7, 7, 11, 18, 14, 18 }, { 18, 26, 17, 7, 7, 11, 18, 18, 17 } };
        static const char* const functions[] = { "t_short", "t_typed", "t_macro", "t_dead", "t_func", "t_function", "t_shadowed", "t_empty", "t_bool" };
        enum { count = sizeof(functions) / sizeof(functions[0]) };
        void* mappings[count] = { 0 };
        size_t mapped[count] = { 0 };
        for (uint32_t i = 0; measured && i < (uint32_t)count; i += 1)
        {
            const void* code = c_direct_test_code(obj_path, functions[i], mappings + i, mapped + i);
            measured = code != NULL && ((CDirectTestNone)(uintptr_t)code)() == sizes[c23][i];
            if (!measured)
            {
                fprintf(stderr, "test-direct: sizeof(__PRETTY_FUNCTION__) in %s isn't %d (C%s)\n", functions[i], sizes[c23][i], c23 != 0 ? "23" : "17");
            }
        }
        for (uint32_t i = 0; i < (uint32_t)count; i += 1)
        {
            if (mappings[i] != NULL)
            {
                munmap(mappings[i], mapped[i]);
            }
        }
#endif
        unlink(obj_path);
    }

    static const char* const leaves[] = {
        "int (f)(int a) { return (int)sizeof(__PRETTY_FUNCTION__); }\n",
        "int f(void);\nint f() { return (int)sizeof(__PRETTY_FUNCTION__); }\n",
        "typedef int arr4[4];\nint f(arr4 a) { return (int)sizeof(__PRETTY_FUNCTION__); }\n",
        "int f(int a[2 + 1]) { return (int)sizeof(__PRETTY_FUNCTION__); }\n",
        "int f(struct { int a; } *p) { return (int)sizeof(__PRETTY_FUNCTION__); }\n",
        "int f(int *p __attribute__((nonnull))) { return (int)sizeof(__PRETTY_FUNCTION__); }\n",
        "int __attribute__((mode(DI))) f(void) { return (int)sizeof(__PRETTY_FUNCTION__); }\n",
        "int f(__typeof__(1) a) { return (int)sizeof(__PRETTY_FUNCTION__); }\n",
        "int f(int g(int)) { return (int)sizeof(__PRETTY_FUNCTION__); }\n",
        "int f(int (*q)) { return (int)sizeof(__PRETTY_FUNCTION__); }\n",
        "unsigned long n;\nint ((*f(void)))[3] { n = sizeof(__PRETTY_FUNCTION__); return 0; }\n",
    };
    bool left = true;
    for (uint32_t i = 0; left && i < (uint32_t)(sizeof(leaves) / sizeof(leaves[0])); i += 1)
    {
        left = c_direct_test_compile_source(leaves[i], obj_path, 1, NULL, NULL);
        if (!left)
        {
            fprintf(stderr, "test-direct: __PRETTY_FUNCTION__ took the direct path: %s", leaves[i]);
        }
    }
    if (!printed || !measured)
    {
        fprintf(stderr, "test-direct: __PRETTY_FUNCTION__ isn't clang's (%s)\n", printed ? "its length" : "its string");
    }
    return printed && measured && left;
}

// glibc's assert in GNU's modes is a statement expression (#3592), which the direct path takes in its one shape by
// rewriting it as the conditional expression it computes: a unit with the shape, in a statement and in an expression
// (SQLite's ALWAYS) and in a dead branch, compiles to the object of the same unit with that expression written out. A
// statement expression of any other shape leaves.
static bool c_direct_test_assert(const char* obj_path)
{
    static const char shaped[] =
        "extern void __assert_fail(const char *assertion, const char *file, unsigned int line, const char *function);\n"
        "#define assert(expr) ((void) sizeof ((expr) ? 1 : 0), __extension__ ({ if (expr) ; else __assert_fail (#expr, __FILE__, __LINE__, __extension__ __PRETTY_FUNCTION__); }))\n"
        "#define ALWAYS(X) ((X) ? 1 : (assert(0), 0))\n"
        "int t_stmt(int x) { assert(x > 0 && (x & 1) == 0); return x * 3; }\n"
        "int t_expr(int *p, int x) { return ALWAYS(p != 0) ? p[x] : -x; }\n"
        "int t_dead(int x) { if (0) { assert(x); } else { x += 1; } return x; }\n"
        "int t_nested(int x) { assert((x ? x : 1) > 0); assert(x != 3); return x; }\n";
    static const char written[] =
        "extern void __assert_fail(const char *assertion, const char *file, unsigned int line, const char *function);\n"
        "#define assert(expr) ((void) sizeof ((expr) ? 1 : 0), __extension__ ((expr) ? (void) 0 : __assert_fail (#expr, __FILE__, __LINE__, __extension__ __PRETTY_FUNCTION__)))\n"
        "#define ALWAYS(X) ((X) ? 1 : (assert(0), 0))\n"
        "int t_stmt(int x) { assert(x > 0 && (x & 1) == 0); return x * 3; }\n"
        "int t_expr(int *p, int x) { return ALWAYS(p != 0) ? p[x] : -x; }\n"
        "int t_dead(int x) { if (0) { assert(x); } else { x += 1; } return x; }\n"
        "int t_nested(int x) { assert((x ? x : 1) > 0); assert(x != 3); return x; }\n";
    char written_path[300];
    snprintf(written_path, sizeof(written_path), "%s.written", obj_path);
    bool ok = c_direct_test_compile_source_keep(shaped, obj_path, NULL, 0, NULL, NULL, NULL) &&
              c_direct_test_compile_source_keep(written, written_path, NULL, 0, NULL, NULL, NULL);
    size_t shaped_size = 0;
    size_t written_size = 0;
    uint8_t* shaped_bytes = ok ? c_direct_test_file(obj_path, &shaped_size) : NULL;
    uint8_t* written_bytes = ok ? c_direct_test_file(written_path, &written_size) : NULL;
    ok = shaped_bytes != NULL && written_bytes != NULL && shaped_size == written_size && memcmp(shaped_bytes, written_bytes, shaped_size) == 0;
    // And it names __assert_fail and the signatures: the code has its call.
    size_t strings_size = 0;
    const uint8_t* strings = c_direct_test_section(shaped_bytes, shaped_size, ".rodata.str1.1", &strings_size);
    ok = ok && strings != NULL && memmem(strings, strings_size, "int t_expr(int *, int)", 23) != NULL && c_direct_test_symbol(obj_path, "__assert_fail").count == 1u;
    free(shaped_bytes);
    free(written_bytes);
    unlink(obj_path);
    unlink(written_path);
    if (!ok)
    {
        fprintf(stderr, "test-direct: glibc's assert compiles to another object than its conditional expression\n");
    }
    // After a comma, as glibc's has it, where the rewrite would happen: another callee, another statement after the
    // call, another then branch.
    static const char* const leaves[] = {
        "int f(int x) { return ((void)0, __extension__ ({ int y = x; y + 1; })); }\n",
        "extern void fail(void);\nint f(int x) { return ((void)0, __extension__ ({ if (x) ; else fail(); }), x); }\n",
        "extern void __assert_fail(void);\nint f(int x) { return ((void)0, __extension__ ({ if (x) ; else __assert_fail(); x; }), x); }\n",
        "extern void __assert_fail(void);\nint f(int x) { return ((void)0, __extension__ ({ if (x) x += 1; else __assert_fail(); }), x); }\n",
        "int f(int x) { return ({ x + 1; }); }\n",
    };
    bool left = true;
    for (uint32_t i = 0; left && i < (uint32_t)(sizeof(leaves) / sizeof(leaves[0])); i += 1)
    {
        left = c_direct_test_compile_source(leaves[i], obj_path, 1, NULL, NULL);
        if (!left)
        {
            fprintf(stderr, "test-direct: a statement expression took the direct path: %s", leaves[i]);
        }
    }
    return ok && left;
}

typedef int (*CDirectTestConstantP)(int*);

// glibc's tolower and toupper under __OPTIMIZE__ (#3592) are __tobody's statement expression, whose definition the direct
// path takes, token for token, as the conditional expression it computes: a unit with glibc's definition compiles to the
// object of the same unit with that expression written out, over each arm (an int, a char, constants in and out of the
// table's range, a call's value, tolower_l's table and arguments). Only the arms the constants select name functions:
// tolower, toupper and g, and __builtin_constant_p's operand makes no code and names nothing, run in-process. A use of
// another body, or of glibc's under another name, leaves.
static bool c_direct_test_tobody(const char* obj_path)
{
#define BUSTER_TOBODY_TEST_DECLARATIONS \
    "extern const int **__ctype_tolower_loc(void);\nextern const int **__ctype_toupper_loc(void);\n" \
    "extern int tolower(int c);\nextern int toupper(int c);\n" \
    "typedef struct { const int *lower; } *Locale;\nextern int __tolower_l(int c, Locale l);\nint g(void);\n"
#define BUSTER_TOBODY_TEST_USES \
    "#define tolower(c) __tobody (c, tolower, *__ctype_tolower_loc (), (c))\n" \
    "#define toupper(c) __tobody (c, toupper, *__ctype_toupper_loc (), (c))\n" \
    "#define __tolower_l(c, l) __tobody (c, __tolower_l, (l)->lower, (c, l))\n" \
    "int t_int(int c) { return tolower(c); }\n" \
    "int t_char(const unsigned char *s) { return toupper(*s) + tolower((unsigned char)s[1]) + toupper((signed char)s[2]); }\n" \
    "int t_constant(void) { return toupper('q') + tolower(300) * 3 + toupper(-200) * 5; }\n" \
    "int t_once(void) { return tolower(g()); }\n" \
    "int t_locale(int c, Locale l) { return __tolower_l(c, l) + __tolower_l((unsigned char)c, l); }\n" \
    "int t_expression(int c, int d) { return tolower(c) == toupper(d) ? tolower(c + d) : 0; }\n"
    static const char shaped[] =
        BUSTER_TOBODY_TEST_DECLARATIONS
        "#define __tobody(c, f, a, args) \\\n"
        "  (__extension__\t\t\t\t\t\t\t\t      \\\n"
        "   ({ int __res;\t\t\t\t\t\t\t      \\\n"
        "      if (sizeof (c) > 1)\t\t\t\t\t\t      \\\n"
        "\t{\t\t\t\t\t\t\t\t      \\\n"
        "\t  if (__builtin_constant_p (c))\t\t\t\t\t      \\\n"
        "\t    {\t\t\t\t\t\t\t\t      \\\n"
        "\t      int __c = (c);\t\t\t\t\t\t      \\\n"
        "\t      __res = __c < -128 || __c > 255 ? __c : (a)[__c];\t\t      \\\n"
        "\t    }\t\t\t\t\t\t\t\t      \\\n"
        "\t  else\t\t\t\t\t\t\t\t      \\\n"
        "\t    __res = f args;\t\t\t\t\t\t      \\\n"
        "\t}\t\t\t\t\t\t\t\t      \\\n"
        "      else\t\t\t\t\t\t\t\t      \\\n"
        "\t__res = (a)[(int) (c)];\t\t\t\t\t      \\\n"
        "      __res; }))\n"
        BUSTER_TOBODY_TEST_USES;
    static const char written[] =
        BUSTER_TOBODY_TEST_DECLARATIONS
        "#define __tobody(c, f, a, args) ((int) (sizeof (c) > 1 ? (__builtin_constant_p (c) ? ((int) (c) < -128 || (int) (c) > 255 ? (int) (c) : (a)[(int) (c)]) : f args) : (a)[(int) (c)]))\n"
        BUSTER_TOBODY_TEST_USES;
#undef BUSTER_TOBODY_TEST_USES
    char written_path[300];
    snprintf(written_path, sizeof(written_path), "%s.written", obj_path);
    bool ok = c_direct_test_compile_source_keep(shaped, obj_path, NULL, 0, NULL, NULL, NULL) &&
              c_direct_test_compile_source_keep(written, written_path, NULL, 0, NULL, NULL, NULL);
    size_t shaped_size = 0;
    size_t written_size = 0;
    uint8_t* shaped_bytes = ok ? c_direct_test_file(obj_path, &shaped_size) : NULL;
    uint8_t* written_bytes = ok ? c_direct_test_file(written_path, &written_size) : NULL;
    const bool same = shaped_bytes != NULL && written_bytes != NULL && shaped_size == written_size && memcmp(shaped_bytes, written_bytes, shaped_size) == 0;
    if (ok && !same)
    {
        fprintf(stderr, "test-direct: glibc's __tobody compiles to another object than its conditional expression\n");
    }
    // The selected arms' calls, and no other: the constants' arms and the char's index the tables.
    const bool named = c_direct_test_symbol(obj_path, "tolower").count == 1u && c_direct_test_symbol(obj_path, "toupper").count == 1u &&
                       c_direct_test_symbol(obj_path, "g").count == 1u && c_direct_test_symbol(obj_path, "__tolower_l").count == 1u &&
                       c_direct_test_symbol(obj_path, "__ctype_toupper_loc").count == 1u;
    if (same && !named)
    {
        fprintf(stderr, "test-direct: glibc's __tobody names other functions than its selected arms call\n");
    }
    ok = same && named;
    free(shaped_bytes);
    free(written_bytes);
    unlink(written_path);
    // __builtin_constant_p's operand, compiled without code: a call it holds names nothing, and its side effects, run,
    // happen nowhere.
    static const char constant_p[] =
        "int g(void);\nint t_named(void) { return __builtin_constant_p(g()); }\n"
        "int t_effects(int *p) { return __builtin_constant_p(++*p) + __builtin_constant_p(*p = 7) * 2 + __builtin_constant_p(3 + 4) * 4 + *p * 8; }\n";
    ok = ok && c_direct_test_compile_source_keep(constant_p, obj_path, NULL, 0, NULL, NULL, NULL) && c_direct_test_symbol(obj_path, "g").count == 0;
#if !__has_feature(memory_sanitizer)
    void* mapping = NULL;
    size_t mapped = 0;
    const void* code = ok ? c_direct_test_code(obj_path, "t_effects", &mapping, &mapped) : NULL;
    int value = 5;
    ok = code != NULL && ((CDirectTestConstantP)(uintptr_t)code)(&value) == 4 + 5 * 8 && value == 5;
    if (mapping != NULL)
    {
        munmap(mapping, mapped);
    }
#endif
    if (same && named && !ok)
    {
        fprintf(stderr, "test-direct: __builtin_constant_p's operand is evaluated\n");
    }
    unlink(obj_path);
    // glibc's body with one token changed, and glibc's under another name.
    static const char* const leaves[] = {
        BUSTER_TOBODY_TEST_DECLARATIONS
        "#define __tobody(c, f, a, args) (__extension__ ({ int __res; if (sizeof (c) > 1) { if (__builtin_constant_p (c)) { int __c = (c); __res = __c < -128 || __c > 256 ? __c : (a)[__c]; } else __res = f args; } else __res = (a)[(int) (c)]; __res; }))\n"
        "int f(int c) { return __tobody (c, tolower, *__ctype_tolower_loc (), (c)); }\n",
        BUSTER_TOBODY_TEST_DECLARATIONS
        "#define __tobody(c, f, a, args) (__extension__ ({ int __res; if (sizeof (c) > 1) { if (__builtin_constant_p (c)) { int __c = (c); __res = __c < -128 || __c > 255 ? __c : (a)[__c]; } else __res = f args; } else __res = (a)[(int) (c)]; __res; }))\n"
        "#define __tobody2(c, f, a, args) (__extension__ ({ int __res; if (sizeof (c) > 1) { if (__builtin_constant_p (c)) { int __c = (c); __res = __c < -128 || __c > 255 ? __c : (a)[__c]; } else __res = f args; } else __res = (a)[(int) (c)]; __res; }))\n"
        "int f(int c) { return __tobody2 (c, tolower, *__ctype_tolower_loc (), (c)); }\n",
        BUSTER_TOBODY_TEST_DECLARATIONS
        "#define __tobody(c, f, a, b) (__extension__ ({ int __res; if (sizeof (c) > 1) { if (__builtin_constant_p (c)) { int __c = (c); __res = __c < -128 || __c > 255 ? __c : (a)[__c]; } else __res = f b; } else __res = (b)[(int) (c)]; __res; }))\n"
        "int f(int c) { return __tobody (c, tolower, *__ctype_tolower_loc (), (c)); }\n",
    };
#undef BUSTER_TOBODY_TEST_DECLARATIONS
    bool left = true;
    for (uint32_t i = 0; left && i < (uint32_t)(sizeof(leaves) / sizeof(leaves[0])); i += 1)
    {
        left = c_direct_test_compile_source(leaves[i], obj_path, 1, NULL, NULL);
        if (!left)
        {
            fprintf(stderr, "test-direct: a body that isn't glibc's __tobody took the direct path: %s", leaves[i]);
        }
    }
    return ok && left;
}

typedef double (*CDirectTestRound)(double);
typedef float (*CDirectTestRoundf)(float);
typedef double (*CDirectTestMixed)(double, int);
typedef long (*CDirectTestLive)(long, double);

// __builtin_ceil, __builtin_floor and their float forms (#3592) are computed inline as the full pipeline computes them:
// each special input's result, run, is this process's own __builtin_ceil's or __builtin_floor's bits (clang's ceil and
// floor, which match the full pipeline's helper), MXCSR's DAZ makes a denormal zero, and no exception flag is raised.
static bool c_direct_test_round(const char* obj_path)
{
    static const char source[] =
        "double t_ceil(double x) { return __builtin_ceil(x); }\n"
        "double t_floor(double x) { return __builtin_floor(x); }\n"
        "float t_ceilf(float x) { return __builtin_ceilf(x); }\n"
        "float t_floorf(float x) { return __builtin_floorf(x); }\n"
        "double t_mixed(double x, int n) { return __builtin_ceil(n) + __builtin_floor(x + x); }\n"
        "long t_live(long a, double x) { return a * 3 + (long)__builtin_floor(x) + a * 5; }\n";
    bool ok = c_direct_test_compile_source_keep(source, obj_path, NULL, 0, NULL, NULL, NULL);
#if !__has_feature(memory_sanitizer)
    static const char* const names[] = { "t_ceil", "t_floor", "t_ceilf", "t_floorf", "t_mixed", "t_live" };
    enum { count = sizeof(names) / sizeof(names[0]) };
    void* mappings[count] = { 0 };
    size_t mapped[count] = { 0 };
    const void* code[count] = { 0 };
    for (uint32_t i = 0; ok && i < (uint32_t)count; i += 1)
    {
        code[i] = c_direct_test_code(obj_path, names[i], mappings + i, mapped + i);
        ok = code[i] != NULL;
    }
    static const uint64_t inputs[] = {
        UINT64_C(0x7ff8000000000001), UINT64_C(0x7ff0000000000001), UINT64_C(0xfff4000000000000), UINT64_C(0x7ff0000000000000),
        UINT64_C(0xfff0000000000000), UINT64_C(0), UINT64_C(0x8000000000000000), UINT64_C(1), UINT64_C(0x8000000000000001),
        UINT64_C(0x000fffffffffffff), UINT64_C(0x3fe0000000000000), UINT64_C(0xbfe0000000000000), UINT64_C(0x3ff8000000000000),
        UINT64_C(0xbff8000000000000), UINT64_C(0x4330000000000000), UINT64_C(0x432fffffffffffff), UINT64_C(0xc32fffffffffffff),
        UINT64_C(0x3ff0000000000000), UINT64_C(0x400c000000000000), UINT64_C(0xc00c000000000000), UINT64_C(0x4415af1d78b58c40),
        UINT64_C(0x3fefffffffffffff), UINT64_C(0xbfefffffffffffff), UINT64_C(0x3f50624dd2f1a9fc), UINT64_C(0xc0c3880000000001),
    };
    const unsigned int csr = _mm_getcsr();
    for (uint32_t daz = 0; ok && daz < 2u; daz += 1)
    {
        for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(inputs) / sizeof(inputs[0])); i += 1)
        {
            double bits = 0;
            memcpy(&bits, &inputs[i], 8);
            const volatile double x = bits;
            const volatile float xf = (float)bits;
            // This process's own results, in its default mode and stored before MXCSR changes: clang moves a
            // computation it takes as pure across _mm_setcsr. With DAZ, a denormal is a zero of its sign.
            const bool denormal = (inputs[i] & UINT64_C(0x7ff0000000000000)) == 0 && (inputs[i] & UINT64_C(0x000fffffffffffff)) != 0;
            const uint64_t zero = inputs[i] & UINT64_C(0x8000000000000000);
            double zero_value = 0;
            memcpy(&zero_value, &zero, 8);
            const volatile double ceil_theirs = daz != 0 && denormal ? zero_value : __builtin_ceil(x);
            const volatile double floor_theirs = daz != 0 && denormal ? zero_value : __builtin_floor(x);
            const volatile float ceilf_theirs = __builtin_ceilf(xf);
            const volatile float floorf_theirs = __builtin_floorf(xf);
            _mm_setcsr((csr & ~0x3fu & ~0x40u) | (daz != 0 ? 0x40u : 0u));
            const double ceil_ours = ((CDirectTestRound)(uintptr_t)code[0])(x);
            const double floor_ours = ((CDirectTestRound)(uintptr_t)code[1])(x);
            const float ceilf_ours = ((CDirectTestRoundf)(uintptr_t)code[2])(xf);
            const float floorf_ours = ((CDirectTestRoundf)(uintptr_t)code[3])(xf);
            const unsigned int raised = _mm_getcsr() & 0x3fu;
            _mm_setcsr(csr);
            // The flags the inputs' signaling NaNs raise (invalid, once each way) are clang's too; none other is.
            const bool signaling = (inputs[i] & UINT64_C(0x7ff8000000000000)) == UINT64_C(0x7ff0000000000000) && (inputs[i] & UINT64_C(0x000fffffffffffff)) != 0;
            const double ceil_expected = ceil_theirs;
            const double floor_expected = floor_theirs;
            const float ceilf_expected = ceilf_theirs;
            const float floorf_expected = floorf_theirs;
            ok = memcmp(&ceil_ours, &ceil_expected, 8) == 0 && memcmp(&floor_ours, &floor_expected, 8) == 0 && memcmp(&ceilf_ours, &ceilf_expected, 4) == 0 &&
                 memcmp(&floorf_ours, &floorf_expected, 4) == 0 && (signaling || raised == 0);
            if (!ok)
            {
                fprintf(stderr, "test-direct: ceil or floor of %016llx (DAZ %u) differs (flags %#x)\n", (unsigned long long)inputs[i], daz, raised);
            }
        }
    }
    // An int argument converted, an expression's, and a value live in a register across the sequence.
    ok = ok && ((CDirectTestMixed)(uintptr_t)code[4])(-2.75, -2) == -8.0 && ((CDirectTestMixed)(uintptr_t)code[4])(7.5, 7) == 22.0 &&
         ((CDirectTestLive)(uintptr_t)code[5])(7, 2.5) == 58;
    for (uint32_t i = 0; i < (uint32_t)count; i += 1)
    {
        if (mappings[i] != NULL)
        {
            munmap(mappings[i], mapped[i]);
        }
    }
#endif
    unlink(obj_path);
    static const char* const leaves[] = {
        "double f(void) { return __builtin_ceil(1.0, 2.0); }\n",
        "double f(int *p) { return __builtin_floor(p); }\n",
        "struct s { int a; };\ndouble f(struct s v) { return __builtin_ceil(v); }\n",
    };
    bool left = true;
    for (uint32_t i = 0; left && i < (uint32_t)(sizeof(leaves) / sizeof(leaves[0])); i += 1)
    {
        left = c_direct_test_compile_source(leaves[i], obj_path, 1, NULL, NULL);
        if (!left)
        {
            fprintf(stderr, "test-direct: a ceil or floor that clang refuses took the direct path: %s", leaves[i]);
        }
    }
    if (!ok)
    {
        fprintf(stderr, "test-direct: ceil and floor aren't the full pipeline's\n");
    }
    return ok && left;
}

typedef int (*CDirectTestChain)(int);

// Exercise both directions across the former 512-name limit, with distinct branch targets.
static bool c_direct_test_user_labels(const char* obj_path)
{
    char source[32768] = "int t_labels(int x) { switch (x) { case -1: goto L512; case 7: goto L1; default: goto L0; } L0: return x;\n";
    size_t length = strlen(source);
    for (uint32_t i = 1u; i <= 512u; i += 1u)
    {
        length += (size_t)sprintf(source + length, "L%u: x += 1; goto L%u;\n", i, i - 1u);
    }
    strcpy(source + length, "}\nint reuse(void) { int L512 = 3; goto L512; L512: return L512; }\n");
    bool ok = c_direct_test_compile_source_keep(source, obj_path, NULL, 0, NULL, NULL, NULL);
#if !__has_feature(memory_sanitizer)
    void* mapping = NULL;
    size_t mapped = 0;
    if (ok)
    {
        const CDirectTestChain run = (CDirectTestChain)(uintptr_t)c_direct_test_code(obj_path, "t_labels", &mapping, &mapped);
        ok = run != NULL && run(-1) == 511 && run(7) == 8 && run(37) == 37;
    }
    if (mapping != NULL)
    {
        munmap(mapping, mapped);
    }
#endif
    unlink(obj_path);
    return ok;
}

// A function's statements nest up to BUSTER_FSTMT_FRAMES frames (#3592): an `else if` chain takes one a branch, and
// SQLite's shell.c's do_meta_command has 72. A chain of 200 compiles and runs; one of 300 leaves.
static bool c_direct_test_statement_depth(const char* obj_path)
{
    bool ok = true;
    for (uint32_t round = 0; ok && round < 2u; round += 1)
    {
        const uint32_t branches = round == 0 ? 200u : 300u;
        char* source = (char*)malloc(64u * branches + 128u);
        ok = source != NULL;
        size_t length = 0;
        if (ok)
        {
            length += (size_t)sprintf(source + length, "int t_chain(int x)\n{\n    if (x == 0) { return 1000; }\n");
            for (uint32_t i = 1; i < branches; i += 1)
            {
                length += (size_t)sprintf(source + length, "    else if (x == %u) { return %u; }\n", i, 1000u + i * 3u);
            }
            sprintf(source + length, "    else { return -1; }\n}\n");
            ok = round == 0 ? c_direct_test_compile_source_keep(source, obj_path, NULL, 0, NULL, NULL, NULL) : c_direct_test_compile_source(source, obj_path, 1, NULL, NULL);
        }
#if !__has_feature(memory_sanitizer)
        if (ok && round == 0)
        {
            void* mapping = NULL;
            size_t mapped = 0;
            const void* code = c_direct_test_code(obj_path, "t_chain", &mapping, &mapped);
            ok = code != NULL && ((CDirectTestChain)(uintptr_t)code)(0) == 1000 && ((CDirectTestChain)(uintptr_t)code)(150) == 1450 &&
                 ((CDirectTestChain)(uintptr_t)code)(199) == 1597 && ((CDirectTestChain)(uintptr_t)code)(200) == -1;
            if (mapping != NULL)
            {
                munmap(mapping, mapped);
            }
        }
#endif
        unlink(obj_path);
        free(source);
        if (!ok)
        {
            fprintf(stderr, "test-direct: an else-if chain of %u branches %s\n", branches, round == 0 ? "didn't compile and run" : "took the direct path");
        }
    }
    return ok;
}

typedef int (*CDirectTestThree)(int, int, int);

// A sizeof operand has no code, and no value of it holds a register (#3616): releasing a call's argument or a comma's
// left side there freed rax, under the live `a * b`, and the next value went into it.
static bool c_direct_test_unevaluated_registers(const char* obj_path)
{
    static const char source[] =
        "int t_pick(int a, int b) { return a + b; }\n"
        "int t_call(int a, int b, int c) { return (a * b) + (int)sizeof(t_pick(a + 1, 0)) * c; }\n"
        "int t_comma(int a, int b, int c) { return (a * b) + (int)sizeof((a + 1, c)) * c; }\n"
        "int t_after(int a, int b, int c) { return (a * b) + c * (int)sizeof(t_pick(a - 1, b + 1)); }\n";
    bool ok = c_direct_test_compile_source_keep(source, obj_path, NULL, 0, NULL, NULL, NULL);
#if !__has_feature(memory_sanitizer)
    static const char* const names[] = { "t_call", "t_comma", "t_after" };
    enum { count = sizeof(names) / sizeof(names[0]) };
    void* mappings[count] = { 0 };
    size_t mapped[count] = { 0 };
    for (uint32_t i = 0; ok && i < (uint32_t)count; i += 1)
    {
        const void* code = c_direct_test_code(obj_path, names[i], mappings + i, mapped + i);
        ok = code != NULL && ((CDirectTestThree)(uintptr_t)code)(3, 2, 5) == 26;
    }
    for (uint32_t i = 0; i < (uint32_t)count; i += 1)
    {
        if (mappings[i] != NULL)
        {
            munmap(mappings[i], mapped[i]);
        }
    }
#endif
    unlink(obj_path);
    if (!ok)
    {
        fprintf(stderr, "test-direct: a sizeof operand freed a live register\n");
    }
    return ok;
}

// What the called function received: its first argument's bits (seven flags for the stack case) and its last.
typedef struct CDirectTestFlagsSeen CDirectTestFlagsSeen;
struct CDirectTestFlagsSeen
{
    uint64_t bits;
    int last;
};

// MemorySanitizer can't see what uninstrumented code passes, so the functions are only compiled there, and the callees
// left out.
#if !__has_feature(memory_sanitizer)
static CDirectTestFlagsSeen c_direct_test_flags_seen;

static int c_direct_test_flags_bool(bool value, int last)
{
    c_direct_test_flags_seen = (CDirectTestFlagsSeen){ .bits = value, .last = last };
    return 0;
}

static int c_direct_test_flags_long(long value, int last)
{
    c_direct_test_flags_seen = (CDirectTestFlagsSeen){ .bits = (uint64_t)value, .last = last };
    return 0;
}

static int c_direct_test_flags_unsigned(unsigned long value, int last)
{
    c_direct_test_flags_seen = (CDirectTestFlagsSeen){ .bits = value, .last = last };
    return 0;
}

static int c_direct_test_flags_double(double value, int last)
{
    uint64_t bits = 0;
    memcpy(&bits, &value, 8);
    c_direct_test_flags_seen = (CDirectTestFlagsSeen){ .bits = bits, .last = last };
    return 0;
}

static int c_direct_test_flags_stack(bool b0, bool b1, bool b2, bool b3, bool b4, bool b5, bool b6, int last)
{
    const uint64_t bits = (uint64_t)b0 | (uint64_t)b1 << 1 | (uint64_t)b2 << 2 | (uint64_t)b3 << 3 | (uint64_t)b4 << 4 | (uint64_t)b5 << 5 | (uint64_t)b6 << 6;
    c_direct_test_flags_seen = (CDirectTestFlagsSeen){ .bits = bits, .last = last };
    return 0;
}
#endif

// The callee is passed as an integer: every function pointer type goes in a register as one does.
typedef int (*CDirectTestFlags)(uintptr_t callee, long x, double d, int a, int b);

// A call's last argument that is a comparison stays in the flags while the earlier arguments are converted to their
// parameters' types (#3659). Every conversion that sets the flags materializes it first: an integer's, a 128-bit
// integer's and a floating value's to _Bool, an unsigned long's to double and a double's to unsigned long, and a
// bit-field's extraction; the comparison of two ints or of two doubles, the last of eight arguments on the stack.
// A conversion to __int128 does too, but the direct path passes an __int128 argument wrongly, and isn't run here.
static bool c_direct_test_flags_arguments(const char* obj_path)
{
    static const char source[] =
        "struct Bits { int v : 5; unsigned u : 7; };\n"
        "int t_int(int (*f)(_Bool, int), long x, double d, int a, int b) { int i = (int)x; return f(i, a < b); }\n"
        "int t_not(int (*f)(_Bool, int), long x, double d, int a, int b) { int i = (int)x; return f(i, !(a < b)); }\n"
        "int t_long(int (*f)(_Bool, int), long x, double d, int a, int b) { return f(x, a == b); }\n"
        "int t_char(int (*f)(_Bool, int), long x, double d, int a, int b) { signed char c = (signed char)x; return f(c, a >= b); }\n"
        "int t_i128(int (*f)(_Bool, int), long x, double d, int a, int b) { __int128 w = x; return f(w, a < b); }\n"
        "int t_double(int (*f)(_Bool, int), long x, double d, int a, int b) { return f(d, a < b); }\n"
        "int t_float(int (*f)(_Bool, int), long x, double d, int a, int b) { float g = (float)d; return f(g, a > b); }\n"
        "int t_to_double(int (*f)(double, int), long x, double d, int a, int b) { unsigned long u = (unsigned long)x; return f(u, a < b); }\n"
        "int t_to_unsigned(int (*f)(unsigned long, int), long x, double d, int a, int b) { return f(d, a <= b); }\n"
        "int t_bits(int (*f)(long, int), long x, double d, int a, int b) { struct Bits s = { 0, 0 }; s.v = (int)x; return f(s.v, a < b); }\n"
        "int t_bits_bool(int (*f)(_Bool, int), long x, double d, int a, int b) { struct Bits s = { 0, 0 }; s.u = (unsigned)x; return f(s.u, a != b); }\n"
        "int t_double_cmp(int (*f)(_Bool, int), long x, double d, int a, int b) { int i = (int)x; return f(i, d < a); }\n"
        "int t_stack(int (*f)(_Bool, _Bool, _Bool, _Bool, _Bool, _Bool, _Bool, int), long x, double d, int a, int b)\n"
        "{\n"
        "    int i = (int)x;\n"
        "    return f(i, i + 1, i - 1, i, i, i, i, a < b);\n"
        "}\n";
    bool ok = c_direct_test_compile_source_keep(source, obj_path, NULL, 0, NULL, NULL, NULL);
#if !__has_feature(memory_sanitizer)
    static const char* const names[] = {
        "t_int", "t_not", "t_long", "t_char", "t_i128", "t_double", "t_float", "t_to_double", "t_to_unsigned", "t_bits", "t_bits_bool",
        "t_double_cmp", "t_stack",
    };
    enum { count = sizeof(names) / sizeof(names[0]) };
    void* mappings[count] = { 0 };
    size_t mapped[count] = { 0 };
    CDirectTestFlags code[count] = { 0 };
    for (uint32_t i = 0; ok && i < (uint32_t)count; i += 1)
    {
        code[i] = (CDirectTestFlags)(uintptr_t)c_direct_test_code(obj_path, names[i], mappings + i, mapped + i);
        ok = code[i] != NULL;
    }
    static const long xs[] = { -5, -2, -1, 0, 1, 2, 7, 15 };
    // Each double, for the unsigned long, is one it holds; a NaN is true.
    static const double ds[] = { 0.0, -0.0, 0.5, 3.0, 1e19, 1.5e19, -2.5, __builtin_nan("") };
    enum { unsigned_ds = 6 };
    for (uint32_t k = 0; ok && k < 9u * (uint32_t)(sizeof(xs) / sizeof(xs[0])); k += 1)
    {
        const int a = (int)(k % 3u);
        const int b = (int)(k / 3u % 3u);
        const long x = xs[k / 9u];
        const double d = ds[k / 9u];
        const int i = (int)x;
        const struct { signed v : 5; unsigned u : 7; } bits = { (signed)x, (unsigned)x };
        const double u = (double)(unsigned long)x;
        uint64_t u_bits = 0;
        memcpy(&u_bits, &u, 8);
        const struct
        {
            uintptr_t callee;
            uint64_t bits;
            int last;
        } expected[count] = {
            { (uintptr_t)c_direct_test_flags_bool, i != 0, a < b },
            { (uintptr_t)c_direct_test_flags_bool, i != 0, !(a < b) },
            { (uintptr_t)c_direct_test_flags_bool, x != 0, a == b },
            { (uintptr_t)c_direct_test_flags_bool, (signed char)x != 0, a >= b },
            { (uintptr_t)c_direct_test_flags_bool, x != 0, a < b },
            { (uintptr_t)c_direct_test_flags_bool, d != 0.0, a < b },
            { (uintptr_t)c_direct_test_flags_bool, (float)d != 0.0f, a > b },
            { (uintptr_t)c_direct_test_flags_double, u_bits, a < b },
            { (uintptr_t)c_direct_test_flags_unsigned, k / 9u < unsigned_ds ? (uint64_t)d : 0u, a <= b },
            { (uintptr_t)c_direct_test_flags_long, (uint64_t)(long)bits.v, a < b },
            { (uintptr_t)c_direct_test_flags_bool, bits.u != 0, a != b },
            { (uintptr_t)c_direct_test_flags_bool, i != 0, d < a },
            { (uintptr_t)c_direct_test_flags_stack, (uint64_t)(i != 0) * 0x79u | (uint64_t)(i + 1 != 0) << 1 | (uint64_t)(i - 1 != 0) << 2, a < b },
        };
        for (uint32_t f = 0; ok && f < (uint32_t)count; f += 1)
        {
            // The conversion of a double to unsigned long runs only on doubles it holds.
            if (f != 8u || k / 9u < unsigned_ds)
            {
                c_direct_test_flags_seen = (CDirectTestFlagsSeen){ .bits = UINT64_MAX, .last = -1 };
                code[f](expected[f].callee, x, d, a, b);
                ok = c_direct_test_flags_seen.bits == expected[f].bits && c_direct_test_flags_seen.last == expected[f].last;
                if (!ok)
                {
                    fprintf(stderr, "test-direct: %s(%ld, %g, %d, %d) passed %#llx and %d, not %#llx and %d\n", names[f], x, d, a, b,
                            (unsigned long long)c_direct_test_flags_seen.bits, c_direct_test_flags_seen.last, (unsigned long long)expected[f].bits,
                            expected[f].last);
                }
            }
        }
    }
    for (uint32_t i = 0; i < (uint32_t)count; i += 1)
    {
        if (mappings[i] != NULL)
        {
            munmap(mappings[i], mapped[i]);
        }
    }
#endif
    unlink(obj_path);
    if (!ok)
    {
        fprintf(stderr, "test-direct: a call's comparison argument took an earlier conversion's flags\n");
    }
    return ok;
}

typedef int (*CDirectTestPick)(int, int);
typedef double (*CDirectTestMix)(int);
typedef long (*CDirectTestWide)(int);
typedef int (*CDirectTestSide)(int*);
typedef int (*CDirectTestOne)(int);

// Dead arms (#3592): a `?:` or an `if` whose condition is a constant checks its dead side as an operand of sizeof is,
// with no code and no symbol, as the full pipeline drops it. musl's isnan(), signbit() and FORCE_EVAL() of a float or a
// double have a long double side, a call that only code would refuse; and its a_ctz_l() names a_ctz_32 on a 64-bit
// target. The live side keeps its value, in the common type, as an rvalue. A dead branch with a declaration, a jump, a
// loop or a label has code as before; and a dead side's call is still checked, as a sizeof operand's is.
static bool c_direct_test_dead_arms(const char* obj_path)
{
    static const char musl[] =
        "int __fpclassifyl(long double);\n"
        "int __signbitl(long double);\n"
        "static __inline unsigned __FLOAT_BITS(float __f) { union {float __f; unsigned __i;} __u; __u.__f = __f; return __u.__i; }\n"
        "static __inline unsigned long long __DOUBLE_BITS(double __f) { union {double __f; unsigned long long __i;} __u; __u.__f = __f; return __u.__i; }\n"
        "#define isnan(x) ( sizeof(x) == sizeof(float) ? (__FLOAT_BITS(x) & 0x7fffffff) > 0x7f800000 : \\\n"
        "    sizeof(x) == sizeof(double) ? (__DOUBLE_BITS(x) & -1ULL>>1) > 0x7ffULL<<52 : __fpclassifyl(x) == 0)\n"
        "#define signbit(x) ( sizeof(x) == sizeof(float) ? (int)(__FLOAT_BITS(x)>>31) : \\\n"
        "    sizeof(x) == sizeof(double) ? (int)(__DOUBLE_BITS(x)>>63) : __signbitl(x) )\n"
        "static inline void fp_force_evalf(float x) { volatile float y; y = x; }\n"
        "static inline void fp_force_eval(double x) { volatile double y; y = x; }\n"
        "static inline void fp_force_evall(long double x) { volatile long double y; y = x; }\n"
        "#define FORCE_EVAL(x) do { if (sizeof(x) == sizeof(float)) { fp_force_evalf(x); } \\\n"
        "    else if (sizeof(x) == sizeof(double)) { fp_force_eval(x); } else { fp_force_evall(x); } } while(0)\n"
        "static inline int a_ctz_32(unsigned x) { return (int)x; }\n"
        "static inline int a_ctz_64(unsigned long x) { return (int)x; }\n"
        "static inline int a_ctz_l(unsigned long x) { return (sizeof(long) < 8) ? a_ctz_32(x) : a_ctz_64(x); }\n"
        "int t_isnan(double x) { return isnan(x); }\n"
        "int t_signbitf(float x) { return signbit(x); }\n"
        "double t_force(double x) { FORCE_EVAL(x); return x; }\n"
        "int t_ctz(unsigned long x) { return a_ctz_l(x); }\n"
        "int never_and(int);\n"
        "int never_or(int);\n"
        "int t_logic(int x) { return (0 && never_and(x)) + (1 || never_or(x)); }\n";
    bool ok = c_direct_test_compile_source_keep(musl, obj_path, NULL, 0, NULL, NULL, NULL);
    static const char* const present[] = { "__FLOAT_BITS", "__DOUBLE_BITS", "fp_force_eval", "a_ctz_64", "a_ctz_l" };
    static const char* const absent[] = { "__fpclassifyl", "__signbitl", "fp_force_evall", "fp_force_evalf", "a_ctz_32", "never_and", "never_or" };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(present) / sizeof(present[0])); i += 1)
    {
        ok = c_direct_test_symbol(obj_path, present[i]).count == 1u;
    }
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(absent) / sizeof(absent[0])); i += 1)
    {
        ok = c_direct_test_symbol(obj_path, absent[i]).count == 0u;
    }
    if (!ok)
    {
        fprintf(stderr, "test-direct: musl's dead arms left the direct path or kept a symbol\n");
    }

    // The values, run: no function calls another, so that their section runs where it is copied.
    static const char values[] =
        "struct S { int a, b; };\n"
        "int t_pick(int a, int b) { return 1 ? a : b; }\n"
        "int t_pick0(int a, int b) { return 0 ? a : b; }\n"
        "double t_mix(int a) { return 1 ? a : 2.5; }\n"
        "double t_mix0(int a) { return 0 ? 2.5 : a; }\n"
        "long t_wide(int a) { return sizeof(a) == 4 ? a : 1L; }\n"
        "int t_side(int *p) { return 0 ? (*p = 7) : 3; }\n"
        "int t_side1(int *p) { return 1 ? 4 : (*p = 7); }\n"
        "int t_nest(int a) { return sizeof(a) == 8 ? 1 : sizeof(a) == 4 ? a + 1 : 3; }\n"
        "int t_cmp(int a, int b) { return 1 ? a < b : 0; }\n"
        "int t_rec(int a, int b) { struct S s = { a, b }; struct S t = { b, a }; return (0 ? s : t).b * 10 + (1 ? s : t).b; }\n"
        "int t_if(int a) { if (sizeof(a) == 4) { a += 1; } else { a += 2; } return a; }\n"
        "int t_if0(int a) { if (sizeof(a) == 8) { a += 1; } else { a += 2; } return a; }\n"
        "int t_chain(int a) { if (sizeof(a) == 2) { a = 1; } else if (sizeof(a) == 4) { a = 2; } else { a = 3; } return a; }\n"
        "int t_dangle(int a) { if (0) { if (a) a = 5; else a = 6; } return a; }\n"
        "int t_inner(int a) { if (1) { a += 10; } else { if (a) { a = 2; } else { a = 3; } } return a; }\n"
        "int t_void(int *p) { 1 ? (void)(*p = 1) : (void)(*p = 2); 0 ? (void)(*p += 5) : (void)(*p += 7); return *p; }\n"
        "int t_logic(int *p) { return (0 && (*p = 5)) * 10 + (1 || (*p = 6)) + (0 && *p || 1) * 100; }\n"
        "int t_after(int a) { if (1) { a += 1; } else { a = 7; } a = a * 3; if (0) { a = 9; } else { a += 2; } return a * 5 + 1; }\n";
    ok = ok && c_direct_test_compile_source_keep(values, obj_path, NULL, 0, NULL, NULL, NULL);
    if (!ok)
    {
        fprintf(stderr, "test-direct: constant conditions' values left the direct path\n");
    }
#if !__has_feature(memory_sanitizer)
    static const char* const names[] = {
        "t_pick", "t_pick0", "t_mix", "t_mix0", "t_wide", "t_side", "t_side1", "t_nest", "t_cmp", "t_rec",
        "t_if", "t_if0", "t_chain", "t_dangle", "t_inner", "t_void", "t_logic", "t_after",
    };
    enum { count = sizeof(names) / sizeof(names[0]) };
    void* mappings[count] = { 0 };
    size_t mapped[count] = { 0 };
    const void* code[count] = { 0 };
    for (uint32_t i = 0; ok && i < (uint32_t)count; i += 1)
    {
        code[i] = c_direct_test_code(obj_path, names[i], mappings + i, mapped + i);
        ok = code[i] != NULL;
    }
    if (ok)
    {
        int v = 1;
        ok = ((CDirectTestPick)(uintptr_t)code[0])(3, 4) == 3 && ((CDirectTestPick)(uintptr_t)code[1])(3, 4) == 4 &&
             ((CDirectTestMix)(uintptr_t)code[2])(-3) == -3.0 && ((CDirectTestMix)(uintptr_t)code[3])(5) == 5.0 &&
             ((CDirectTestWide)(uintptr_t)code[4])(-2) == -2L && ((CDirectTestSide)(uintptr_t)code[5])(&v) == 3 && v == 1 &&
             ((CDirectTestSide)(uintptr_t)code[6])(&v) == 4 && v == 1 && ((CDirectTestOne)(uintptr_t)code[7])(5) == 6 &&
             ((CDirectTestPick)(uintptr_t)code[8])(1, 2) == 1 && ((CDirectTestPick)(uintptr_t)code[8])(2, 1) == 0 &&
             ((CDirectTestPick)(uintptr_t)code[9])(3, 4) == 34 && ((CDirectTestOne)(uintptr_t)code[10])(1) == 2 &&
             ((CDirectTestOne)(uintptr_t)code[11])(1) == 3 && ((CDirectTestOne)(uintptr_t)code[12])(0) == 2 &&
             ((CDirectTestOne)(uintptr_t)code[13])(1) == 1 && ((CDirectTestOne)(uintptr_t)code[14])(1) == 11 &&
             ((CDirectTestSide)(uintptr_t)code[15])(&v) == 8 && ((CDirectTestSide)(uintptr_t)code[16])(&v) == 101 && v == 8 &&
             ((CDirectTestOne)(uintptr_t)code[17])(1) == 41;
        if (!ok)
        {
            fprintf(stderr, "test-direct: constant conditions ran wrong\n");
        }
    }
    for (uint32_t i = 0; i < (uint32_t)count; i += 1)
    {
        if (mappings[i] != NULL)
        {
            munmap(mappings[i], mapped[i]);
        }
    }
#endif
    unlink(obj_path);

    // A dead branch with code the dead mode doesn't take compiles as before, its call kept; a simple one keeps none.
    static const struct
    {
        const char* source;
        uint32_t calls;
    } branches[] = {
        { "void never(int);\nint f(int a) { if (0) never(a); return a; }\n", 0u },
        { "void never(int);\nint f(int a) { if (sizeof(a) == 4) { a += 1; } else { never(a); } return a; }\n", 0u },
        { "void never(int);\nint f(int a) { if (0) { int z = a; never(z); } return a; }\n", 1u },
        { "void never(int);\nint f(int a) { if (0) { never(a); return 1; } return a; }\n", 1u },
        { "void never(int);\nint f(int a) { if (0) { while (a) never(a); } return a; }\n", 1u },
        { "void never(int);\nint f(int a) { if (0) { l: never(a); } return a; }\n", 1u },
        { "void never(int);\nint f(int a) { if (0) { switch (a) { case 1: never(a); } } return a; }\n", 1u },
        { "void never(int);\nint f(int a) { if (1) { a += 1; } else { do never(a); while (a); } return a; }\n", 1u },
        { "void never(int);\nint f(int a) { if (a) { never(a); } return a; }\n", 1u },
        { "void never(int);\nint f(int a) { if (0) { if (a) never(a); else return 1; } return a; }\n", 1u },
        { "void never(int);\nint f(int a) { if (0) { if (a) { never(a); } } else { a += 1; } return a; }\n", 0u },
        { "void never(int);\nint f(int a) { if (1) { a += 1; } else { a += 2; } never(a); return a; }\n", 1u },
        { "void never(int);\nint f(int a) { if (0) { a += 1; } never(a); return a; }\n", 1u },
    };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(branches) / sizeof(branches[0])); i += 1)
    {
        ok = c_direct_test_compile_source_keep(branches[i].source, obj_path, NULL, 0, NULL, NULL, NULL) &&
             c_direct_test_symbol(obj_path, "never").count == branches[i].calls;
        unlink(obj_path);
        if (!ok)
        {
            fprintf(stderr, "test-direct: a dead branch's code is wrong: %s", branches[i].source);
        }
    }

    // A dead side has no code: each pair's text is as long with a dead side that would have code as without it.
    static const char* const same[][2] = {
        { "int g(int);\nint f(int a) { if (0) { if (a) { a = g(a); } else { a = 2; } } return a; }\n",
          "int g(int);\nint f(int a) { if (0) { } return a; }\n" },
        { "int g(int);\nint f(int a) { if (1) { a += 1; } else { a = g(a); } return a; }\n",
          "int g(int);\nint f(int a) { if (1) { a += 1; } else { } return a; }\n" },
        { "int g(int);\nint f(int a) { return 1 ? a : g(a) + a * 3; }\n",
          "int g(int);\nint f(int a) { return 1 ? a : 0; }\n" },
        { "int g(int);\nint f(int a) { return 0 ? g(a) + a * 3 : a; }\n",
          "int g(int);\nint f(int a) { return 0 ? 0 : a; }\n" },
        { "int g(int);\nint f(int a) { return (0 && g(a)) + (1 || g(a + 1)); }\n",
          "int g(int);\nint f(int a) { return (0 && 0) + (1 || 0); }\n" },
        { "int g(int);\nint f(int a, int b, int c) { return a * b + (1 ? c : g(c)); }\n",
          "int g(int);\nint f(int a, int b, int c) { return a * b + (0 ? g(c) : c); }\n" },
    };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(same) / sizeof(same[0])); i += 1)
    {
        uint32_t dead_text = 0;
        uint32_t empty_text = 0;
        ok = c_direct_test_compile_source(same[i][0], obj_path, 0, &dead_text, NULL) &&
             c_direct_test_compile_source(same[i][1], obj_path, 0, &empty_text, NULL) && dead_text == empty_text;
        if (!ok)
        {
            fprintf(stderr, "test-direct: a dead side has code (%u bytes against %u): %s", dead_text, empty_text, same[i][0]);
        }
    }

    // What leaves: a dead side's call with the wrong arguments, a constant condition's value as an lvalue or a null
    // pointer constant, and an undeclared name in a dead side.
    static const char* const leaves[] = {
        "int g(int);\nint f(void) { return 0 ? g(1, 2) : 0; }\n",
        "int g(int);\nint f(void) { if (0) g(1, 2); return 0; }\n",
        "int g(int *);\nint f(double *p) { return 0 ? g(p) : 0; }\n",
        "int g(int *);\nint f(double *p) { if (0) { g(p); } return 0; }\n",
        "int f(int a, int b) { (1 ? a : b) = 5; return a; }\n",
        "int *f(int x) { return 1 ? 0 : x; }\n",
        "int f(void) { return 0 ? undeclared(1) : 0; }\n",
        "int f(void) { if (0) { undeclared(1); } return 0; }\n",
        "struct S { int a; };\nint f(struct S s) { return 0 && s; }\n",
        "struct S { int a; };\nvoid f(struct S s, struct S t) { (1 ? s : t).a = 5; }\n",
        "struct S { int a; };\nvoid f(struct S s, struct S t) { (0 ? s : t).a = 5; }\n",
        "int *f(int x) { return 0 && x; }\n",
        "int *f(int x) { return 1 || x; }\n",
        "int g(int);\nint f(void) { return 1 || g(1, 2); }\n",
    };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(leaves) / sizeof(leaves[0])); i += 1)
    {
        ok = c_direct_test_compile_source(leaves[i], obj_path, 1, NULL, NULL);
        if (!ok)
        {
            fprintf(stderr, "test-direct: a dead side the direct path took: %s", leaves[i]);
        }
    }
    return ok;
}

// #3577: what the full pipeline's raw lexer still reports in a skipped group (#3655): a UCN that starts a token, a basic,
// control or surrogate character's, leaves the direct path wherever its backslash falls in the skip's blocks (a pad of
// blanks puts it at every offset of the first two, and so the letter after a block's last byte), also after a line splice
// between the backslash and its letter, and after a literal that closes before it. A backslash before another that starts
// none, and UCNs in literals and comments, compile. In C23 a quote after a number's character is a digit separator, which
// opens no literal: where it would hide an event, the unit leaves. An asm label with a '.' leaves (the full pipeline
// refuses one that names a block-scope static's symbol, `f.n`).
static bool c_direct_test_skipped_ucns(const char* obj_path)
{
    bool ok = true;
    for (uint32_t pad = 0; ok && pad < 140u; pad += 1)
    {
        char source[512];
        snprintf(source, sizeof(source), "#if 0\n%*s\\u0041\n#endif\nint f(void) { return 0; }\n", (int)pad, "");
        ok = c_direct_test_compile_source(source, obj_path, 1, NULL, NULL);
        snprintf(source, sizeof(source), "#if 0\n%*s\\\\\nN{LATIN CAPITAL LETTER A}\n#endif\nint f(void) { return 0; }\n", (int)pad, "");
        ok = ok && c_direct_test_compile_source(source, obj_path, 1, NULL, NULL);
        snprintf(source, sizeof(source), "#if 0\n%*s\\\\n \\\nu0041 \"\\u0041\" '\\U00000041' /* \\u0041 */ // \\N{NULL}\n#endif\nint f(void) { return 0; }\n",
                 (int)pad, "");
        ok = ok && c_direct_test_compile_source(source, obj_path, 0, NULL, NULL);
        if (!ok)
        {
            fprintf(stderr, "test-direct: a skipped group's UCN after %u blanks\n", pad);
        }
    }
    static const char* const leaves[] = {
        "#if 1\nint f(void) { return 0; }\n#else\n#error \\U00000001\n#endif\n",
        "#if 0\n\\uD800\n#endif\nint f(void) { return 0; }\n",
        "#if 0\n\"x\" '\\'' \\u0041\n#endif\nint f(void) { return 0; }\n",
        "#if 0\n\\\\  \r\nu0041\n#endif\nint f(void) { return 0; }\n",
        "#if 0\n#if 1\n#define F \\u0045\n#endif\n#endif\nint f(void) { return 0; }\n",
        // Lines this path passes unread, or reads into tokens nothing uses: an #elif's operands after a taken group, a
        // pragma nothing acts on, a definition, an unused argument; all the full pipeline's lexer reads.
        "#if 1\nint x;\n#elif 1 \\u0041\n#endif\nint f(void) { return 0; }\n",
        "#pragma foo \\u0041\nint f(void) { return 0; }\n",
        "#define F \\\\\nu0041\nint f(void) { return 0; }\n",
        "#define G(x) 1\nint y = G(\\N{LATIN CAPITAL LETTER A});\nint f(void) { return 0; }\n",
        "extern int fn __asm__(\"f.n\");\nint f(void) { static int n = 5; return n++ + fn; }\n",
        "int f(void) { static int n = 5; return n++; }\nint fn __asm__(\"f.\" \"n\") = 9;\n",
    };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(leaves) / sizeof(leaves[0])); i += 1)
    {
        ok = c_direct_test_compile_source(leaves[i], obj_path, 1, NULL, NULL);
        if (!ok)
        {
            fprintf(stderr, "test-direct: compiled where the full pipeline reports or refuses: %s", leaves[i]);
        }
    }
    // C23's digit separator before a UCN, and before a comment that holds the group's end; a prefix's quote before a
    // comment's start leaves too. Without C23 each quote opens a literal, as the full pipeline reads it.
    const CDirectTestMode c23 = { .c23 = true };
    static const char separated_ucn[] = "#if 0\nint x = 1'000; \\u0041\n#endif\nint f(void) { return 0; }\n";
    static const char separated_comment[] = "#if 0\nint x = 1'000; /*\n#else\nint y;\n#endif\n*/\n#endif\nint f(void) { return 0; }\n";
    static const char separated_point[] = "#if 0\nint x = 1.'5; \\u0041\n#endif\nint f(void) { return 0; }\n";
    static const char separated_sign[] = "#if 0\nint x = 0x1p-'5; \\u0041\n#endif\nint f(void) { return 0; }\n";
    static const char prefixed[] = "#if 0\nint x = L'a'; /* */\n#endif\nint f(void) { return 0; }\n";
    static const char quoted[] = "#if 0\nint x = c - '0' + 'a'; /* */\n#endif\nint f(void) { return 0; }\n";
    ok = ok && c_direct_test_compile_mode(separated_ucn, obj_path, 1, NULL, NULL, c23) && c_direct_test_compile_mode(separated_comment, obj_path, 1, NULL, NULL, c23) &&
         c_direct_test_compile_mode(separated_point, obj_path, 1, NULL, NULL, c23) && c_direct_test_compile_mode(separated_sign, obj_path, 1, NULL, NULL, c23) &&
         c_direct_test_compile_mode(prefixed, obj_path, 1, NULL, NULL, c23) && c_direct_test_compile_mode(quoted, obj_path, 0, NULL, NULL, c23) &&
         c_direct_test_compile_source(prefixed, obj_path, 0, NULL, NULL) && c_direct_test_compile_source(separated_ucn, obj_path, 0, NULL, NULL);
    return ok;
}

// A line splice in a skipped group (#3577): the line it continues goes on after it, so a '#' there starts a directive only
// where the line had nothing but blanks before the splice, as the full pipeline reads it. Each source compiles on the
// direct path only where it reads them so: the #else that a misread takes or misses names an undeclared Z, or leaves
// `q` undeclared. The splices are tight, "\r\n" and with blanks before the newline, each at every offset of the skip's
// first blocks (a block's last byte among them), in a mode with raw string literals and in one without, before a
// directive, a nested #if, a comment and blanks, and in a literal; then splices in and after a directive's name.
static bool c_direct_test_skipped_splices(const char* obj_path)
{
    static const char* const forms[] = { "\\\n", "\\\r\n", "\\ \t\n" };
    static const char* const sources[] = {
        // After only blanks the next line's #else is a directive, and `q` is declared.
        "#if 0\n%*s%s#else\nint q = 1;\n#endif\nint f(void) { return q; }\n",
        // After text it isn't: the #else group stays skipped.
        "#if 0\n%*sx %s#else\nint q = Z;\n#endif\nint f(void) { return 0; }\n",
        // Nor is a nested #if's, which would take the group's #endif.
        "#if 0\n%*sx %s#if 1\n#endif\nint q = 1;\nint f(void) { return q; }\n",
        // A comment after the splice is no line's first character, and neither is the #else after it.
        "#if 0\n%*sx %s/* c */ #else\nint q = Z;\n#endif\nint f(void) { return 0; }\n",
        // The splice of a line a literal holds.
        "#if 0\n%*s\"x %s#else\"\nint q = Z;\n#endif\nint f(void) { return 0; }\n",
        // Blanks after the splice, then the #else.
        "#if 0\n%*s%s   #else\nint q = 1;\n#endif\nint f(void) { return q; }\n",
    };
    const CDirectTestMode modes[] = { { 0 }, { .raw_strings = 1 } };
    bool ok = true;
    for (uint32_t m = 0; ok && m < 2u; m += 1)
    {
        for (uint32_t form = 0; ok && form < 3u; form += 1)
        {
            for (uint32_t s = 0; ok && s < (uint32_t)(sizeof(sources) / sizeof(sources[0])); s += 1)
            {
                for (uint32_t pad = 0; ok && pad < 140u; pad += 1)
                {
                    char source[512];
                    snprintf(source, sizeof(source), sources[s], (int)pad, "", forms[form]);
                    ok = c_direct_test_compile_mode(source, obj_path, 0, NULL, NULL, modes[m]);
                    if (!ok)
                    {
                        fprintf(stderr, "test-direct: a skipped group's splice, mode %u, form %u, source %u, after %u blanks\n", m, form, s, pad);
                    }
                }
            }
        }
    }
    // A splice after a skipped directive's name, or between its '#' and its name, and a comment between them: where the
    // name goes on past it into another conditional's, or a UCN's backslash follows the name, or a conditional's name
    // follows the comment, the unit leaves; where it stays the same directive, or none, it compiles.
    static const struct
    {
        const char* source;
        int status;
    } names[] = {
        { "#if 0\n#el\\\nse\nint q = 1;\n#endif\nint f(void) { return q; }\n", 1 },
        { "#if 0\n#\\\nendif\nint q = 1;\nint f(void) { return q; }\n", 1 },
        { "#if 0\n# \\\r\n  else\nint q = 1;\n#endif\nint f(void) { return q; }\n", 1 },
        { "#if 0\n#endif\\\nx\nint q = Z;\n#endif\nint f(void) { return 0; }\n", 1 },
        { "#if 0\n#elif\\\nX\nint q = 1;\n#endif\nint f(void) { return 0; }\n", 1 },
        { "#if 0\n#if\\\ndef X\n#endif\n#endif\nint f(void) { return 0; }\n", 1 },
        { "#if 0\n#ifdef\\\nX\n#else\nint q = 1;\n#endif\nint f(void) { return q; }\n", 1 },
        { "#if 0\n#if\\u0041\n#endif\nint f(void) { return 0; }\n", 1 },
        { "#if 0\n#define\\\n X 1\n#endif\nint f(void) { return 0; }\n", 0 },
        { "#if 0\n#endif\\\n\nint q = 1;\nint f(void) { return q; }\n", 0 },
        { "#if 0\n#if\\\n 1\n#else\n#endif\n#else\nint q = 1;\n#endif\nint f(void) { return q; }\n", 0 },
        { "#if 0\n#define A \\\n  #endif\n#endif\nint f(void) { return 0; }\n", 0 },
        { "#if 0\n#define S(x) \\\n#x\n#endif\nint f(void) { return 0; }\n", 0 },
        { "#if 0\n  #endif\nint f(void) { return 0; }\n", 0 },
        { "#if 0\n#/**/else\nint q;\n#endif\nint f(void) { return 0; }\n", 1 },
        { "#if 0\n# /* c */ endif\nint q = 1;\nint f(void) { return q; }\n", 1 },
        { "#if 0\n#/* c\n */elif 1\nint q = 1;\n#endif\nint f(void) { return q; }\n", 1 },
        { "#if 0\n#\\\n/**/endif\nint q = 1;\nint f(void) { return q; }\n", 1 },
        { "#if 0\n#/**/define X\n#else\nint q = 1;\n#endif\nint f(void) { return q; }\n", 0 },
        { "#if 0\n# // c\n#else\nint q = 1;\n#endif\nint f(void) { return q; }\n", 0 },
        { "#if 0\n#/* c */\n#/x\n#else\nint q = 1;\n#endif\nint f(void) { return q; }\n", 0 },
    };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(names) / sizeof(names[0])); i += 1)
    {
        ok = c_direct_test_compile_source(names[i].source, obj_path, names[i].status, NULL, NULL);
        if (!ok)
        {
            fprintf(stderr, "test-direct: a skipped directive's spliced name, expected status %d: %s", names[i].status, names[i].source);
        }
    }
    return ok;
}

// A source the direct path compiles, and what its .rodata holds: a string with its NUL, or else an int's value (none
// where it is negative).
typedef struct CDirectTestData CDirectTestData;
struct CDirectTestData
{
    const char* source;
    const char* string;
    int32_t value;
};

static bool c_direct_test_compiled_data(const char* source, const char* obj_path, CDirectTestData data)
{
    const int32_t word[] = { data.value };
    const void* const expected = data.string != NULL ? (const void*)data.string : data.value >= 0 ? (const void*)word : NULL;
    const size_t bytes = data.string != NULL ? strlen(data.string) + 1u : data.value >= 0 ? sizeof(word) : 0u;
    return c_direct_test_compile_source_with(source, obj_path, 0, NULL, 0, false, NULL, NULL, NULL, NULL, expected, bytes, (CDirectTestMode){ 0 });
}

// A directive among a function-like macro call's arguments (#3717). C leaves it undefined; the full pipeline acts on it
// before the call ends (`#undef V` and `#define V 2` make the call's V 2, `#if 0` drops "zz") or refuses it
// (`#include`), so a line's first '#' there makes the unit leave: in an argument nothing uses (the parentheses' skipper
// of a body that names no parameter, empty or assert's cast), a stringified one, a used one and the identity wrapper's
// (ALWAYS(x), whose `(x)` the window gives). Blanks put the '#' at every offset of the skipper's first two blocks, first
// on its line and after blanks or a comment there. A '#' that starts no line stays an argument's token and compiles,
// with the full pipeline's values: after a token on its line, after a comment that spans lines, and "##" first on a
// line. Then a filler's length before the call puts the window's end (its capacity's) at each of the call's tokens: on
// either side of the directive, and of the wrapper's ')' (the window holds it or not).
static bool c_direct_test_directive_arguments(const char* obj_path)
{
    static const char tail[] = "/* ........................................................................................ */\n";
    static const char* const leaving[] = {
        "#define testcase(x)\n#define V 1\nint f(void) { testcase(a%*s\n#undef V\n#define V 2\n1); return V; }\n%s",
        "#define testcase(x)\n#define V 1\nint f(void) { testcase(a\n%*s#undef V\n#define V 2\n1); return V; }\n%s",
        "#define testcase(x)\nint f(void) { testcase(a\n%*s/* c */ #undef V\n); return 0; }\n%s",
        "#define testcase(x)\nint f(void) { testcase(a%*s\n#include \"none.h\"\n); return 0; }\n%s",
        "#define assert(x) ((void)0)\n#define V 1\nint f(void) { assert(a%*s\n#undef V\n#define V 2\n1); return V; }\n%s",
        "#define S(x) #x\nconst char s[] = S(a%*s\n#if 0\nzz\n#endif\n);\n%s",
        "#define S(x) #x\nconst char s[] = S(a%*s\n#\n);\n%s",
        "#define U(x) x\n#define V 1\nconst int v = U(V +%*s\n#undef V\n#define V 2\nV);\n%s",
        "#define ALWAYS(X) (X)\n#define V 1\nconst int v = ALWAYS(V +%*s\n#undef V\n#define V 2\nV);\n%s",
        "#define ALWAYS(X) (X)\n#define V 1\nconst int v = ALWAYS(V +\n%*s#undef V\n#define V 2\nV);\n%s",
    };
    static const CDirectTestData compiling[] = {
        { "#define S(x) #x\nconst char s[] = S(a %*s# b);\n%s", "a # b", 0 },
        { "#define S(x) #x\nconst char s[] = S(a\n%*sx # b);\n%s", "a x # b", 0 },
        { "#define S(x) #x\nconst char s[] = S(a /*%*s\n*/ # b);\n%s", "a # b", 0 },
        { "#define S(x) #x\nconst char s[] = S(a%*s\n## b);\n%s", "a ## b", 0 },
        { "#define testcase(x)\n#define V 1\nconst int v = testcase(a%*s# b) V;\n%s", NULL, 1 },
        { "#define assert(x) ((void)0)\n#define V 1\nint f(void) { assert(a%*s# b); return V; }\n%s", NULL, -1 },
    };
    bool ok = true;
    for (uint32_t pad = 0; ok && pad < 140u; pad += 1)
    {
        char source[512];
        for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(leaving) / sizeof(leaving[0])); i += 1)
        {
            snprintf(source, sizeof(source), leaving[i], (int)pad, "", tail);
            ok = c_direct_test_compile_source(source, obj_path, 1, NULL, NULL);
            if (!ok)
            {
                fprintf(stderr, "test-direct: compiled a directive among a call's arguments, after %u blanks: %s", pad, source);
            }
        }
        for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(compiling) / sizeof(compiling[0])); i += 1)
        {
            snprintf(source, sizeof(source), compiling[i].source, (int)pad, "", tail);
            ok = c_direct_test_compiled_data(source, obj_path, compiling[i]);
            if (!ok)
            {
                fprintf(stderr, "test-direct: a '#' that starts no line among a call's arguments, after %u blanks: %s", pad, source);
            }
        }
    }
    // A filler before the call, `int w = 0+1+1...;` (`+0` for an even count of tokens), so that the window's end falls on
    // each of the call's tokens in turn, then past it.
    static const char* const window_leaving[] = {
        "#define testcase(x)\n#define V 1\nint w = %s;\nint f(void) { testcase(a b c\n#undef V\n#define V 2\n1); return V; }\n%s",
        "#define S(x) #x\nint w = %s;\nconst char s[] = S(a b c\n#if 0\nzz\n#endif\n);\n%s",
        "#define U(x) x\n#define V 1\nint w = %s;\nconst int v = U(V + 1 + 1\n#undef V\n#define V 2\n+V);\n%s",
        "#define ALWAYS(X) (X)\n#define V 1\nint w = %s;\nconst int v = ALWAYS(V + 1 + 1\n#undef V\n#define V 2\n+V);\n%s",
    };
    static const CDirectTestData window_compiling[] = {
        { "#define ALWAYS(X) (X)\nint w = %s;\nconst int v = ALWAYS(1 + 2 + (3 + 4) + 5 + 6);\n%s", NULL, 21 },
        { "#define testcase(x)\nint w = %s;\nconst int v = testcase(a b c # d e) 1;\n%s", NULL, 1 },
        { "#define S(x) #x\nint w = %s;\nconst char s[] = S(a b c # d e);\n%s", "a b c # d e", 0 },
    };
    for (uint32_t filler = 1940u; ok && filler < 2080u; filler += 1)
    {
        char tokens[2200];
        uint32_t length = (uint32_t)snprintf(tokens, sizeof(tokens), "%s", (filler & 1u) != 0 ? "0" : "+0");
        for (uint32_t k = 0; k < (filler - 1u) / 2u; k += 1)
        {
            tokens[length] = '+';
            tokens[length + 1u] = '1';
            length += 2u;
        }
        tokens[length] = 0;
        char source[2560];
        for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(window_leaving) / sizeof(window_leaving[0])); i += 1)
        {
            snprintf(source, sizeof(source), window_leaving[i], tokens, tail);
            ok = c_direct_test_compile_source(source, obj_path, 1, NULL, NULL);
            if (!ok)
            {
                fprintf(stderr, "test-direct: compiled a directive among a call's arguments after %u tokens, form %u\n", filler, i);
            }
        }
        for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(window_compiling) / sizeof(window_compiling[0])); i += 1)
        {
            snprintf(source, sizeof(source), window_compiling[i].source, tokens, tail);
            ok = c_direct_test_compiled_data(source, obj_path, window_compiling[i]);
            if (!ok)
            {
                fprintf(stderr, "test-direct: a call at the window's end after %u tokens, form %u\n", filler, i);
            }
        }
    }
    return ok;
}

// The texts that two fronts run on random texts found main's front of then misreading (#3716), which the two-pass front
// (#3715) reads as the full pipeline does or leaves, each where the scan's and the windows' blocks and the file's last
// bytes fall at every offset of it; and the two that front still misread.
static bool c_direct_test_front_readings(const char* obj_path)
{
    bool ok = true;
    // A string's line splices are lines, where fast_lex_one lexes the string (a file's last bytes, a macro's argument
    // read a token at a time: a string longer than a window's length byte holds) as where a window does.
    static const char* const lines[] = {
        "int c = (int)sizeof(\"ab\\\ncd\") * 0 + __LINE__;\n/*%*s*/\n",
        "int c = (int)sizeof(\"ab\\\r\ncd\" \"e\\\nf\") * 0 + __LINE__;\n/*%*s*/\n",
        "#define M(x) x\nint c = M((int)sizeof(\"%0300d\\\n%0300d\")) * 0 + __LINE__;\n/*%*s*/\n",
    };
    static const uint32_t expected_lines[] = { 2u, 3u, 3u };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(lines) / sizeof(lines[0])); i += 1)
    {
        for (uint32_t pad = 0; ok && pad < 140u; pad += 1)
        {
            char source[1024];
            if (i == 2u)
            {
                snprintf(source, sizeof(source), lines[i], 0, 0, (int)pad, "");
            }
            else
            {
                snprintf(source, sizeof(source), lines[i], (int)pad, "");
            }
            ok = c_direct_test_compile_source_keep(source, obj_path, NULL, 0, NULL, NULL, NULL) && c_direct_test_data_word(obj_path) == expected_lines[i];
            unlink(obj_path);
            if (!ok)
            {
                fprintf(stderr, "test-direct: the line after a spliced string, source %u, %u bytes after it\n", i, pad);
            }
        }
    }
    // A skipped group's literal that a splice carries on to the next line hides the comment's start there, after a token,
    // with blanks or "\r\n" between the backslash and the newline, and after an escaped backslash that the splice's own
    // follows: the group ends at its #else.
    static const char* const forms[] = { "\\\r\n", "\\ \n", "\\\t \r\n", "\\\\\\\n", "\\\\\\ \n" };
    static const char* const skipped[] = {
        "#if 0\n%*s\"x%sy /*\n#else\nint q = 1;\n/* */\n#endif\nint f(void) { return q; }\n",
        "#if 0\n%*sx '%sy /* '\n#else\nint q = 1;\n/* */\n#endif\nint f(void) { return q; }\n",
    };
    const CDirectTestMode modes[] = { { 0 }, { .raw_strings = 1 } };
    for (uint32_t m = 0; ok && m < 2u; m += 1)
    {
        for (uint32_t form = 0; ok && form < (uint32_t)(sizeof(forms) / sizeof(forms[0])); form += 1)
        {
            for (uint32_t s = 0; ok && s < (uint32_t)(sizeof(skipped) / sizeof(skipped[0])); s += 1)
            {
                for (uint32_t pad = 0; ok && pad < 140u; pad += 1)
                {
                    char source[512];
                    snprintf(source, sizeof(source), skipped[s], (int)pad, "", forms[form]);
                    ok = c_direct_test_compile_mode(source, obj_path, 0, NULL, NULL, modes[m]);
                    if (!ok)
                    {
                        fprintf(stderr, "test-direct: a skipped literal's splice, mode %u, form %u, source %u, after %u blanks\n", m, form, s, pad);
                    }
                }
            }
        }
    }
    // A splice right after an escaped backslash: the escape takes the byte after the splice, and the literal goes on,
    // here to its closing quote before the comment that hides the #else. That reading leaves the direct path; the
    // literal's end at the newline compiled `q`.
    static const char* const escapes[] = { "\\\\\n", "\\\\ \n", "\\\\\r\n" };
    for (uint32_t form = 0; ok && form < (uint32_t)(sizeof(escapes) / sizeof(escapes[0])); form += 1)
    {
        for (uint32_t pad = 0; ok && pad < 140u; pad += 1)
        {
            char source[512];
            snprintf(source, sizeof(source), "#if 0\n%*s\"ab%scd\" /* c\n#else\nint q = 1;\n/* */\n#endif\nint f(void) { return 0; }\n", (int)pad, "", escapes[form]);
            ok = c_direct_test_compile_source(source, obj_path, 1, NULL, NULL);
            if (!ok)
            {
                fprintf(stderr, "test-direct: an escaped backslash before a skipped literal's splice, form %u, after %u blanks\n", form, pad);
            }
        }
    }
    // A literal's prefix whose last byte ends a block, its quote the next byte: one literal.
    static const char* const prefixed[] = {
        "int a0; int a1; int a2; int a3; int a4; int a5;\n%*s\nconst char* s = u8\"abcdefghijklmn\";\nint f(void) { return s[0]; }\n",
        "int a0; int a1; int a2;\n%*s\nint f(void) { return u8\"ab\"[1] + (int)sizeof(u8\"abcdefghijklmnop\"); }\n",
    };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(prefixed) / sizeof(prefixed[0])); i += 1)
    {
        for (uint32_t pad = 0; ok && pad < 140u; pad += 1)
        {
            char source[512];
            snprintf(source, sizeof(source), prefixed[i], (int)pad, "");
            ok = c_direct_test_compile_source(source, obj_path, 0, NULL, NULL);
            if (!ok)
            {
                fprintf(stderr, "test-direct: a literal's prefix at the window's last block, source %u, after %u blanks\n", i, pad);
            }
        }
    }
    // A line comment that a backslash, blanks and a newline splice goes on to the next line, for the full pipeline and
    // clang (which warns): in text, at a file's end, on a directive's line and in a skipped group, the unit leaves. Read
    // as the comment's end, each compiled (Z is no name, and a second #endif none of its own) or left for Z.
    static const char* const comments[] = {
        "int a; // c \\ \nint b = Z;\nint q = 1;\nint f(void) { return q; }\n/*%*s*/\n",
        "int a; // c \\\t \r\nint b = Z;\nint q = 1;\nint f(void) { return q; }\n/*%*s*/\n",
        "#define X 1 // c \\ \nint b = Z;\nint f(void) { return X; }\n/*%*s*/\n",
        "#if 0\n// c \\ \n#endif\n#endif\nint f(void) { return 0; }\n/*%*s*/\n",
        "int q = 1;\nint f(void) { return q; }\n/*%*s*/ // c \\  \nint b = Z;\n",
    };
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(comments) / sizeof(comments[0])); i += 1)
    {
        for (uint32_t pad = 0; ok && pad < 140u; pad += 1)
        {
            char source[512];
            snprintf(source, sizeof(source), comments[i], (int)pad, "");
            ok = c_direct_test_compile_source(source, obj_path, 1, NULL, NULL);
            if (!ok)
            {
                fprintf(stderr, "test-direct: a line comment's spliced newline, source %u, %u bytes after it\n", i, pad);
            }
        }
    }
    // An identifier of more than 65,535 bytes leaves. Main's front of then lexed one longer than a window's span again
    // by one window after another, forever.
    const uint32_t long_name = 70000u;
    char* const source = (char*)malloc(long_name + 64u);
    ok = ok && source != NULL;
    if (ok)
    {
        memcpy(source, "int a;\nint ", 11);
        memset(source + 11, 'n', long_name);
        memcpy(source + 11 + long_name, ";\nint b;\n", 10);
        ok = c_direct_test_compile_source(source, obj_path, 1, NULL, NULL);
        if (!ok)
        {
            fprintf(stderr, "test-direct: an identifier of %u bytes\n", long_name);
        }
    }
    free(source);
    // A u8 string is a char array before C23 and a char8_t (unsigned char) array in C23, which the direct path leaves.
    static const char u8_source[] = "int f(void) { return u8\"\\xff\"[0]; }\n";
    ok = ok && c_direct_test_compile_mode(u8_source, obj_path, 0, NULL, NULL, (CDirectTestMode){ 0 }) &&
         c_direct_test_compile_mode(u8_source, obj_path, 1, NULL, NULL, (CDirectTestMode){ .c23 = true });
    return ok;
}

// A lone carriage return (#3719), a '\r' with no '\n' after it, ends a line for clang and the full pipeline. #3719's
// two texts, whose objects the direct path wrote with other values than theirs (a line it didn't count; a line comment
// it read on past one, over a definition), leave it after 0 to 139 blanks, with the file's end right after them (its
// last bytes are fast_lex_one's) and with a comment after them (the windows'); with "\r\n" in its place each compiles,
// its .data the value clang gives. A header whose last byte is one leaves too, and one that ends in "\r\n" compiles.
static bool c_direct_test_lone_returns(const char* obj_path)
{
    static const char* const sources[] = {
        "%*sint a;%sint b = __LINE__;\n%s",
        "%*sint v; // x%s#define V 2\n#ifndef V\n#define V 1\n#endif\nint w = V;\n%s",
    };
    static const char trailer[] = "/* A comment after the text, so that its bytes are the windows' and the scan's, not the file's last bytes that "
                                  "fast_lex_one lexes: 0123456789 0123456789 0123456789 0123456789 0123456789 */\n";
    bool ok = true;
    for (uint32_t s = 0; ok && s < (uint32_t)(sizeof(sources) / sizeof(sources[0])); s += 1)
    {
        for (uint32_t pad = 0; ok && pad < 140u; pad += 1)
        {
            for (uint32_t t = 0; ok && t < 2u; t += 1)
            {
                char source[1024];
                snprintf(source, sizeof(source), sources[s], (int)pad, "", "\r", t != 0 ? trailer : "");
                ok = c_direct_test_compile_source(source, obj_path, 1, NULL, NULL);
                snprintf(source, sizeof(source), sources[s], (int)pad, "", "\r\n", t != 0 ? trailer : "");
                uint32_t text_length = 0;
                uint32_t symbol_count = 0;
                ok = ok && c_direct_test_compile_source_keep(source, obj_path, NULL, 0, &text_length, &symbol_count, NULL) && c_direct_test_data_word(obj_path) == 2u;
                unlink(obj_path);
                if (!ok)
                {
                    fprintf(stderr, "test-direct: a lone carriage return, text %u after %u blanks%s\n", s, pad, t != 0 ? ", a comment after it" : "");
                }
            }
        }
    }
    char directory[256];
    char header[320];
    snprintf(directory, sizeof(directory), "/tmp/buster_direct_test_%d_returns", (int)getpid());
    snprintf(header, sizeof(header), "%s/returns.h", directory);
    ok = ok && mkdir(directory, 0700) == 0;
    static const char* const endings[] = { "\r", "\r\n" };
    for (uint32_t e = 0; ok && e < 2u; e += 1)
    {
        FILE* const file = fopen(header, "wb");
        ok = file != NULL && fputs("extern int h;", file) != EOF && fputs(endings[e], file) != EOF;
        ok = (file == NULL || fclose(file) == 0) && ok;
        const char* directories[1] = { directory };
        ok = ok && c_direct_test_compile_source_with("#include <returns.h>\nint f(void) { return h; }\n", obj_path, e == 0 ? 1 : 0, directories, 1, false, NULL, NULL,
                                                     NULL, NULL, NULL, 0, (CDirectTestMode){ 0 });
        if (!ok)
        {
            fprintf(stderr, "test-direct: a header that ends in %s\n", e == 0 ? "a lone carriage return" : "\"\\r\\n\"");
        }
    }
    unlink(header);
    rmdir(directory);
    return ok;
}

// What the dependency test expects of the records (#3592): the paths after the test's directory, in order, and the flags.
typedef struct CDirectTestDependency CDirectTestDependency;
struct CDirectTestDependency
{
    const char* path;
    bool used;
    bool system;
};

typedef struct CDirectTestDependencies CDirectTestDependencies;
struct CDirectTestDependencies
{
    const char* directory;
    const CDirectTestDependency* expected;
    uint32_t expected_count;
    bool accept;
    bool called;
    bool matched;
};

// CDirectRequest.dependencies for the test: whether the records are the expected ones (any, without a list), and the
// test's answer.
static bool c_direct_test_dependency_records(void* context, const CDirectDependency* files, uint32_t count)
{
    CDirectTestDependencies* const test = (CDirectTestDependencies*)context;
    const size_t prefix = strlen(test->directory);
    bool matched = test->expected == NULL || count == test->expected_count;
    for (uint32_t i = 0; matched && test->expected != NULL && i < count; i += 1)
    {
        const CDirectTestDependency want = test->expected[i];
        const bool absolute = want.path[0] == '/';
        const size_t length = strlen(want.path);
        matched = files[i].used == want.used && files[i].system == want.system && files[i].length == strlen(files[i].path) &&
                  (absolute ? files[i].length == length && memcmp(files[i].path, want.path, length) == 0
                            : files[i].length == prefix + 1u + length && memcmp(files[i].path, test->directory, prefix) == 0 && files[i].path[prefix] == '/' &&
                                  memcmp(files[i].path + prefix + 1u, want.path, length) == 0);
        if (!matched)
        {
            fprintf(stderr, "test-direct: dependency %u is %.*s (used %d, system %d), not %s (used %d, system %d)\n", i, (int)files[i].length, files[i].path,
                    files[i].used, files[i].system, want.path, want.used, want.system);
        }
    }
    if (test->expected != NULL && count != test->expected_count)
    {
        fprintf(stderr, "test-direct: %u dependency records, not %u\n", count, test->expected_count);
    }
    test->called = true;
    test->matched = matched;
    return test->accept;
}

// -MD's records (#3592) of a unit that reads its files every way the direct path reads them, against the full pipeline's
// pp_dependency_observe: in the order of their first reading, one record a file (two spellings of one file make one,
// under the first: sys/t.h, a system header's in s.h and the main file's by another spelling, is then a user file); a
// file skipped by its guard or #pragma once, and one a __has_include finds, read too; a system
// header's when every reading was one, where a reading (an include, a skip, a __has_include) is as much a system
// header's as its includer is, and
// #pragma GCC system_header makes the rest of a header one, and the header in its later inclusions, but is ignored in the
// main file; the predefines file a system
// header, an -include file one when the search found it in a system directory; the main file not used. Then a rule the
// driver can't make leaves before the object is written, and so does a __has_include that finds a directory.
static bool c_direct_test_dependencies(const char* obj_path)
{
    char directory[128];
    snprintf(directory, sizeof(directory), "/tmp/buster_direct_deps_%d", (int)getpid());
    static const char* const subdirectories[] = { "", "/inc", "/sys", "/inc/sub" };
    static const struct
    {
        const char* name;
        const char* text;
    } files[] = {
        { "predefs.h", "#define __x86_64__ 1\n#define __LP64__ 1\n#define __STDC__ 1\n#define __STDC_VERSION__ 201710L\n" },
        { "forced.h", "int forced;\n" },
        { "sys/sysforced.h", "int sysforced;\n" },
        { "inc/g.h", "#ifndef G_H\n#define G_H\nint g;\n#endif\n" },
        { "inc/o.h", "#pragma once\nint o;\n" },
        { "inc/p.h", "int p;\n" },
        { "sys/s.h", "#include \"t.h\"\n#include <u.h>\n#include <u.h>\n#include <q.h>\n#if __has_include(<p2.h>)\n#endif\n" },
        { "inc/q.h", "#ifndef Q_H\n#define Q_H\n#pragma GCC system_header\nint q;\n#endif\n" },
        { "inc/p2.h", "int p2;\n" },
        { "sys/t.h", "int t;\n" },
        { "inc/u.h", "#ifndef U_H\n#define U_H\nint u;\n#endif\n" },
        { "inc/h.h", "#ifdef SECOND\n#include <k2.h>\n#endif\n#include <k.h>\n#pragma GCC system_header\n#include <w.h>\n" },
        { "inc/k.h", "int k;\n" },
        { "inc/k2.h", "int k2;\n" },
        { "inc/w.h", "int w;\n" },
        { "inc/m.h", "int m;\n" },
        { "main.c",
          "#include <g.h>\n"
          "#include <g.h>\n"
          "#include <o.h>\n"
          "#include <o.h>\n"
          "#if __has_include(<p.h>) && __has_include(<o.h>) && !__has_include(<absent.h>)\n"
          "int probed;\n"
          "#endif\n"
          "#include <s.h>\n"
          "#include \"sys/../sys/t.h\"\n"
          "#include <u.h>\n"
          "#include <q.h>\n"
          "#include \"inc/../inc/g.h\"\n"
          "#include <h.h>\n"
          "#define SECOND\n"
          "#include <h.h>\n"
          "#include <m.h>\n"
          "int x;\n" },
        { "dir.c", "#if __has_include(<sub>)\n#endif\nint x;\n" },
    };
    static const CDirectTestDependency expected[] = {
        { "predefs.h", true, true },
        { "forced.h", true, false },
        { "sys/sysforced.h", true, true },
        { "main.c", false, false },
        { "inc/g.h", true, false },
        { "inc/o.h", true, false },
        { "inc/p.h", true, false },
        { "sys/s.h", true, true },
        { "sys/t.h", true, false },
        { "inc/u.h", true, false },
        { "inc/q.h", true, true },
        { "inc/p2.h", true, true },
        { "inc/h.h", true, false },
        { "inc/k.h", true, false },
        { "inc/w.h", true, true },
        { "inc/k2.h", true, true },
        { "inc/m.h", true, false },
    };
    char path[256];
    bool ok = true;
    for (uint32_t i = 0; i < sizeof(subdirectories) / sizeof(subdirectories[0]); i += 1)
    {
        snprintf(path, sizeof(path), "%s%s", directory, subdirectories[i]);
        ok = mkdir(path, 0700) == 0 && ok;
    }
    for (uint32_t i = 0; ok && i < sizeof(files) / sizeof(files[0]); i += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", directory, files[i].name);
        FILE* const file = fopen(path, "wb");
        ok = file != NULL && fputs(files[i].text, file) != EOF;
        ok = (file == NULL || fclose(file) == 0) && ok;
    }
    char user[160];
    char system[160];
    char predefines[160];
    char forced[160];
    char main_path[160];
    char dir_path[160];
    snprintf(user, sizeof(user), "%s/inc", directory);
    snprintf(system, sizeof(system), "%s/sys", directory);
    snprintf(predefines, sizeof(predefines), "%s/predefs.h", directory);
    snprintf(forced, sizeof(forced), "%s/forced.h", directory);
    snprintf(main_path, sizeof(main_path), "%s/main.c", directory);
    snprintf(dir_path, sizeof(dir_path), "%s/dir.c", directory);
    const char* const directories[2] = { user, system };
    static const uint8_t levels[2] = { 0, 1 };
    const char* const includes[2] = { forced, "sysforced.h" };
    CDirectTestDependencies test = {
        .directory = directory,
        .expected = expected,
        .expected_count = (uint32_t)(sizeof(expected) / sizeof(expected[0])),
        .accept = true,
    };
    CDirectRequest request = {
        .input_path = main_path,
        .output_path = obj_path,
        .predefines_path = predefines,
        .directories = directories,
        .directory_system = levels,
        .directory_count = 2,
        .includes = includes,
        .include_count = 2,
        .pic = true,
        .unwind_tables = true,
        .quiet = true,
        .release = true,
        .dependencies = c_direct_test_dependency_records,
        .dependency_context = &test,
    };
    unlink(obj_path);
    ok = ok && c_direct_try_compile(&request) == 0 && test.called && test.matched && access(obj_path, F_OK) == 0;
    // A rule the driver can't make: the unit leaves, and no object is written.
    unlink(obj_path);
    test = (CDirectTestDependencies){
        .directory = directory,
        .expected = expected,
        .expected_count = (uint32_t)(sizeof(expected) / sizeof(expected[0])),
    };
    ok = ok && c_direct_try_compile(&request) == 1 && test.called && test.matched && access(obj_path, F_OK) != 0;
    // What leaves when the unit collects records and compiles when it doesn't: a __has_include that finds a directory,
    // which the full pipeline's search goes on past; a __has_include of a macro (#3608); and a line marker's or #line's
    // file name, which would change the system header level.
    static const char* const leaving[] = {
        "#if __has_include(<sub>)\n#endif\nint x;\n",
        "#define H <g.h>\n#if __has_include(H)\n#endif\nint x;\n",
        "# 7 \"other.c\" 3\nint x;\n",
        "#line 7 \"other.c\"\nint x;\n",
    };
    // Without the records, the first compiles here; the others leave all the same (#3577): this path doesn't expand a
    // __has_include operand's macro, whose answer may be the full pipeline's other, nor follow a file name __FILE__ takes.
    static const int without_records[] = { 0, 1, 1, 1 };
    request.input_path = dir_path;
    request.include_count = 0;
    for (uint32_t i = 0; ok && i < sizeof(leaving) / sizeof(leaving[0]); i += 1)
    {
        FILE* const file = fopen(dir_path, "wb");
        ok = file != NULL && fputs(leaving[i], file) != EOF;
        ok = (file == NULL || fclose(file) == 0) && ok;
        test = (CDirectTestDependencies){ .directory = directory, .accept = true };
        request.dependencies = c_direct_test_dependency_records;
        ok = ok && c_direct_try_compile(&request) == 1 && !test.called && access(obj_path, F_OK) != 0;
        request.dependencies = NULL;
        ok = ok && c_direct_try_compile(&request) == without_records[i];
        unlink(obj_path);
        if (!ok)
        {
            fprintf(stderr, "test-direct: dependency case %u\n", i);
        }
    }
    // A line marker's number alone, and #line's, change nothing a record sees. __has_include and __has_include_next are
    // defined, as clang's builtin macros are, to defined, #ifdef, #ifndef, #elifdef and #elifndef: each case reads p.h
    // where they are and k.h where they aren't.
    static const char* const staying[] = {
        "# 7\nint x;\n#include <p.h>\n",
        "#line 7\nint x;\n#include <p.h>\n",
        "#ifdef __has_include\n#include <p.h>\n#else\n#include <k.h>\n#endif\n",
        "#ifndef __has_include_next\n#include <k.h>\n#else\n#include <p.h>\n#endif\n",
        "#if defined(__has_include) && defined __has_include_next\n#include <p.h>\n#else\n#include <k.h>\n#endif\n",
        "#if 0\n#elifdef __has_include\n#include <p.h>\n#else\n#include <k.h>\n#endif\n",
        "#if 0\n#elifndef __has_include_next\n#include <k.h>\n#else\n#include <p.h>\n#endif\n",
    };
    for (uint32_t i = 0; ok && i < sizeof(staying) / sizeof(staying[0]); i += 1)
    {
        FILE* const file = fopen(dir_path, "wb");
        ok = file != NULL && fputs(staying[i], file) != EOF;
        ok = (file == NULL || fclose(file) == 0) && ok;
        static const CDirectTestDependency alone[] = {
            { "predefs.h", true, true },
            { "dir.c", false, false },
            { "inc/p.h", true, false },
        };
        test = (CDirectTestDependencies){ .directory = directory, .expected = alone, .expected_count = 3, .accept = true };
        request.dependencies = c_direct_test_dependency_records;
        // #elifdef and #elifndef are C23's: before it, the full pipeline's warning (#3577) leaves the direct path.
        request.c23 = i >= 5u;
        ok = ok && c_direct_try_compile(&request) == 0 && test.called && test.matched;
        request.c23 = false;
        unlink(obj_path);
        if (!ok)
        {
            fprintf(stderr, "test-direct: dependency case %u that stays\n", i);
        }
    }
    // The tables' bound: the predefines file, the main file and 4,094 headers fill them, and one more header leaves.
    char* const many = (char*)malloc((size_t)BUSTER_FPP_MAX_DEPENDENCIES * 24u);
    uint32_t written = 0;
    for (uint32_t i = 0; ok && many != NULL && i + 1u < BUSTER_FPP_MAX_DEPENDENCIES; i += 1)
    {
        snprintf(path, sizeof(path), "%s/inc/sub/%u.h", directory, i);
        FILE* const file = fopen(path, "wb");
        ok = file != NULL && fclose(file) == 0;
        written += ok ? 1u : 0u;
    }
    uint32_t length = 0;
    for (uint32_t i = 0; ok && many != NULL && i + 2u < BUSTER_FPP_MAX_DEPENDENCIES; i += 1)
    {
        length += (uint32_t)snprintf(many + length, 24u, "#include <sub/%u.h>\n", i);
    }
    for (uint32_t extra = 0; ok && many != NULL && extra < 2u; extra += 1)
    {
        FILE* const file = fopen(dir_path, "wb");
        ok = file != NULL && fwrite(many, 1, length, file) == length;
        if (ok && extra != 0)
        {
            ok = fprintf(file, "#include <sub/%u.h>\n", BUSTER_FPP_MAX_DEPENDENCIES - 2u) > 0;
        }
        ok = (file == NULL || fclose(file) == 0) && ok;
        test = (CDirectTestDependencies){ .directory = directory, .accept = true };
        request.dependencies = c_direct_test_dependency_records;
        const int status = ok ? c_direct_try_compile(&request) : -2;
        ok = ok && status == (extra == 0 ? 0 : 1) && test.called == (extra == 0);
        unlink(obj_path);
        if (!ok)
        {
            fprintf(stderr, "test-direct: %u files read, status %d\n", BUSTER_FPP_MAX_DEPENDENCIES + extra, status);
        }
    }
    ok = ok && many != NULL;
    free(many);
    for (uint32_t i = 0; i < written; i += 1)
    {
        snprintf(path, sizeof(path), "%s/inc/sub/%u.h", directory, i);
        unlink(path);
    }
    for (uint32_t i = 0; i < sizeof(files) / sizeof(files[0]); i += 1)
    {
        snprintf(path, sizeof(path), "%s/%s", directory, files[i].name);
        unlink(path);
    }
    for (uint32_t i = sizeof(subdirectories) / sizeof(subdirectories[0]); i > 0; i -= 1)
    {
        snprintf(path, sizeof(path), "%s%s", directory, subdirectories[i - 1u]);
        rmdir(path);
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// The differential (#3577): `test-direct --differential [--jobs N] [--direct-floor N] DIRECTORY...`. Every C file under
// the directories is compiled with -c by this executable twice, in a worker process of the run's (#2658): by default,
// where the direct path compiles what it can and leaves the rest to the full pipeline, and with --no-direct, the full
// pipeline alone. The two must exit alike and print the same bytes, standard output and errors together. The direct path
// compiled a file itself where its run exited 0 without a line in the log BUSTER_TEST_DIRECT_BAILS names; fewer such
// files than --direct-floor fail the run, as a direct path that took none would leave nothing compared.

#define BUSTER_C_DIRECT_DIFFERENTIAL_CAPTURE_BYTES (UINT64_C(64) << 20)
#define BUSTER_C_DIRECT_DIFFERENTIAL_REPORTS 20u

// Appends ITEM, which the list then owns, to a list of strings; frees it and returns false where memory runs out.
static bool c_direct_differential_push(char*** items, uint32_t* count, uint32_t* capacity, char* item)
{
    bool ok = item != NULL;
    if (ok && *count == *capacity)
    {
        const uint32_t grown = *capacity == 0 ? 256u : *capacity * 2u;
        char** bigger = realloc(*items, (size_t)grown * sizeof(char*));
        ok = bigger != NULL;
        if (ok)
        {
            *items = bigger;
            *capacity = grown;
        }
    }
    if (ok)
    {
        (*items)[*count] = item;
        *count += 1u;
    }
    else
    {
        free(item);
    }
    return ok;
}

static int c_direct_differential_order(const void* left, const void* right)
{
    return strcmp(*(const char* const*)left, *(const char* const*)right);
}

// Appends the regular files named *.c under ROOT, at every depth, to FILES: a stack of directories walks the tree (the
// call graph allows no recursion), and a link is followed to neither a file nor a directory. False where a directory
// can't be read or memory runs out.
static bool c_direct_differential_collect(const char* root, char*** files, uint32_t* file_count, uint32_t* file_capacity)
{
    char** stack = NULL;
    uint32_t depth = 0;
    uint32_t stack_capacity = 0;
    bool ok = c_direct_differential_push(&stack, &depth, &stack_capacity, strdup(root));
    while (ok && depth > 0)
    {
        depth -= 1u;
        char* directory = stack[depth];
        DIR* handle = opendir(directory);
        ok = handle != NULL;
        if (!ok)
        {
            fprintf(stderr, "test-direct: %s: %s\n", directory, strerror(errno));
        }
        for (struct dirent* entry = ok ? readdir(handle) : NULL; ok && entry != NULL; entry = readdir(handle))
        {
            const char* name = entry->d_name;
            const size_t name_length = strlen(name);
            const size_t directory_length = strlen(directory);
            if (name[0] != '.')
            {
                char* path = malloc(directory_length + name_length + 2u);
                ok = path != NULL;
                struct stat stats = { 0 };
                if (ok)
                {
                    memcpy(path, directory, directory_length);
                    path[directory_length] = '/';
                    memcpy(path + directory_length + 1u, name, name_length + 1u);
                    ok = lstat(path, &stats) == 0;
                }
                if (ok && S_ISDIR(stats.st_mode))
                {
                    ok = c_direct_differential_push(&stack, &depth, &stack_capacity, path);
                }
                else if (ok && S_ISREG(stats.st_mode) && name_length > 2u && strcmp(name + name_length - 2u, ".c") == 0)
                {
                    ok = c_direct_differential_push(files, file_count, file_capacity, path);
                }
                else
                {
                    free(path);
                }
            }
        }
        if (handle != NULL)
        {
            closedir(handle);
        }
        free(directory);
    }
    while (depth > 0)
    {
        depth -= 1u;
        free(stack[depth]);
    }
    free(stack);
    return ok;
}

// The work directory's three files of run RUN (file RUN / 2's, by default where RUN is even, with --no-direct where it
// is odd): its standard output and errors, its object, its bail log.
static void c_direct_differential_names(const char* work, uint32_t run, char* capture, char* object, char* bails, size_t capacity)
{
    snprintf(capture, capacity, "%s/%u.txt", work, run);
    snprintf(object, capacity, "%s/%u.o", work, run);
    snprintf(bails, capacity, "%s/%u.bails", work, run);
}

int main_source_command_pooled(int argc, char** argv);

// A worker of the differential (#2658): a child of this process, forked once, which runs the runs the parent gives it in
// its own process one after another (main_source_command_pooled, whose runs share their arenas), rather than a child that
// executes this compiler for each. Each compile had paid a process's start: on a 4-CPU Xeon VM a tiny file's -c took
// 2.2 ms in Release and 19.0 ms under TSan, of which 16.8 ms was the start alone (-dumpversion: the sanitizer's runtime,
// the PIE's 330,000 relocations, the arenas' shadow); ASan's LeakSanitizer scanned every process's globals at its exit.
typedef struct CDirectWorker CDirectWorker;
struct CDirectWorker
{
    pid_t pid;
    // The parent's ends of the worker's pipes: the runs it sends, a run's index each, and the results it reads, a run's
    // index and wait status each.
    int runs;
    int results;
    // The run it is running, or UINT32_MAX.
    uint32_t run;
};

// In a worker: each run whose index INPUT gives, run as c_direct_differential's child of a run ran it, and its index
// and status written to OUTPUT; it ends at INPUT's end. A run is FILES[run / 2]'s with -c, with --no-direct where the run
// is odd: its standard input /dev/null, its standard output and errors into its capture, its object into its own file,
// without core files and with 120 s of CPU past what the worker took before it (a run's SIGXCPU ends the worker, whose
// status the parent then gives the run). The environment is the comparison's own: no BUSTER_NO_DIRECT and no
// SOURCE_DATE_EPOCH, either of which turns the direct path off, and BUSTER_TEST_DIRECT_BAILS naming the run's log for the
// default run alone. A run's status is a child's that exited with the command's: the compile's exit status, or, where it
// ends the process (exit, a signal, a sanitizer's report), the worker's.
static __attribute__((noreturn)) void c_direct_differential_work(int input, int output, const char* self, const char* work, char* const* files)
{
    const int null_input = open("/dev/null", O_RDONLY | O_CLOEXEC);
    const struct rlimit core = { 0 };
    const bool started = null_input >= 0 && dup2(null_input, 0) == 0 && setrlimit(RLIMIT_CORE, &core) == 0 && unsetenv("BUSTER_NO_DIRECT") == 0 &&
                         unsetenv("SOURCE_DATE_EPOCH") == 0;
    const int saved_output = dup(1);
    const int saved_errors = dup(2);
    uint32_t run = 0;
    bool working = started && saved_output >= 0 && saved_errors >= 0;
    while (working && read(input, &run, sizeof(run)) == (ssize_t)sizeof(run))
    {
        char capture[512];
        char object[512];
        char bails[512];
        c_direct_differential_names(work, run, capture, object, bails, sizeof(capture));
        const bool full = (run & 1u) != 0;
        const int captured = open(capture, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        struct rusage usage = { 0 };
        struct rlimit cpu = { 0 };
        const bool limited = getrusage(RUSAGE_SELF, &usage) == 0 && getrlimit(RLIMIT_CPU, &cpu) == 0;
        const rlim_t taken = (rlim_t)usage.ru_utime.tv_sec + (rlim_t)usage.ru_stime.tv_sec + 1u;
        cpu.rlim_cur = cpu.rlim_max == RLIM_INFINITY || taken + 120u < cpu.rlim_max ? taken + 120u : cpu.rlim_max;
        const bool named = full ? unsetenv("BUSTER_TEST_DIRECT_BAILS") == 0 : setenv("BUSTER_TEST_DIRECT_BAILS", bails, 1) == 0;
        fflush(NULL);
        const bool ready = captured >= 0 && limited && named && setrlimit(RLIMIT_CPU, &cpu) == 0 && dup2(captured, 1) == 1 && dup2(captured, 2) == 2;
        int status = W_EXITCODE(127, 0);
        if (ready)
        {
            char* direct_arguments[] = { (char*)self, (char*)"-c", files[run / 2u], (char*)"-o", object, NULL };
            char* full_arguments[] = { (char*)self, (char*)"--no-direct", (char*)"-c", files[run / 2u], (char*)"-o", object, NULL };
            const int code = full ? main_source_command_pooled(6, full_arguments) : main_source_command_pooled(5, direct_arguments);
            status = W_EXITCODE(code & 0xff, 0);
        }
        fflush(NULL);
        working = dup2(saved_output, 1) == 1 && dup2(saved_errors, 2) == 2;
        if (captured >= 0)
        {
            close(captured);
        }
        const uint32_t result[2] = { run, (uint32_t)status };
        working = working && write(output, result, sizeof(result)) == (ssize_t)sizeof(result);
    }
    _exit(working ? 0 : 127);
}

// Forks a worker into WORKER: its pipes, and the child's work. The child closes the parent's ends of every worker's
// pipes it inherited (the WORKERS before this one's, COUNT in all). False where it couldn't start.
static bool c_direct_differential_fork(CDirectWorker* worker, CDirectWorker* workers, uint32_t count, const char* self, const char* work, char* const* files)
{
    int runs[2] = { -1, -1 };
    int results[2] = { -1, -1 };
    bool ok = pipe2(runs, O_CLOEXEC) == 0 && pipe2(results, O_CLOEXEC) == 0;
    fflush(NULL);
    const pid_t child = ok ? fork() : -1;
    if (child == 0)
    {
        for (uint32_t i = 0; i < count; i += 1u)
        {
            if (workers[i].pid > 0 && workers + i != worker)
            {
                close(workers[i].runs);
                close(workers[i].results);
            }
        }
        close(runs[1]);
        close(results[0]);
        c_direct_differential_work(runs[0], results[1], self, work, files);
    }
    ok = ok && child > 0;
    for (uint32_t side = 0; side < 2u; side += 1u)
    {
        if (runs[side] >= 0 && (side == 0 || !ok))
        {
            close(runs[side]);
        }
        if (results[side] >= 0 && (side == 1 || !ok))
        {
            close(results[side]);
        }
    }
    *worker = (CDirectWorker){
        .pid = ok ? child : 0,
        .runs = ok ? runs[1] : -1,
        .results = ok ? results[0] : -1,
        .run = UINT32_MAX,
    };
    return ok;
}

// Gives WORKER its next run, *NEXT of RUN_COUNT, or, where none is left, closes its runs, which ends it.
static bool c_direct_differential_give(CDirectWorker* worker, uint32_t* next, uint32_t run_count)
{
    bool ok = true;
    if (*next < run_count)
    {
        ok = write(worker->runs, next, sizeof(*next)) == (ssize_t)sizeof(*next);
        worker->run = ok ? *next : UINT32_MAX;
        *next += (uint32_t)ok;
    }
    else if (worker->runs >= 0)
    {
        close(worker->runs);
        worker->runs = -1;
    }
    return ok;
}

// The file at PATH in memory the caller frees (*length its bytes), an empty one where there is none; null where it
// can't be read whole.
static char* c_direct_differential_read(const char* path, uint64_t* length)
{
    *length = 0;
    char* bytes = NULL;
    const int descriptor = open(path, O_RDONLY | O_CLOEXEC);
    struct stat stats = { 0 };
    if (descriptor < 0)
    {
        bytes = errno == ENOENT ? calloc(1, 1) : NULL;
    }
    else if (fstat(descriptor, &stats) == 0 && S_ISREG(stats.st_mode) && (uint64_t)stats.st_size <= BUSTER_C_DIRECT_DIFFERENTIAL_CAPTURE_BYTES)
    {
        bytes = calloc((uint64_t)stats.st_size + 1u, 1);
        bool reading = bytes != NULL;
        while (reading && *length < (uint64_t)stats.st_size)
        {
            const ssize_t got = read(descriptor, bytes + *length, (uint64_t)stats.st_size - *length);
            reading = got > 0 || (got < 0 && errno == EINTR);
            *length += got > 0 ? (uint64_t)got : 0u;
        }
        if (bytes != NULL && *length != (uint64_t)stats.st_size)
        {
            free(bytes);
            bytes = NULL;
        }
    }
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    return bytes;
}

static void c_direct_differential_print_status(const char* who, int status)
{
    if (WIFEXITED(status))
    {
        fprintf(stderr, "%s exited %d", who, WEXITSTATUS(status));
    }
    else if (WIFSIGNALED(status))
    {
        fprintf(stderr, "%s was killed by signal %d", who, WTERMSIG(status));
    }
    else
    {
        fprintf(stderr, "%s ended with wait status %d", who, status);
    }
}

// Compares file FILE's two runs (statuses STATUSES[0], by default, and STATUSES[1], with --no-direct) and removes their
// files: whether they exited alike and printed the same bytes. *DIRECT: whether the direct path compiled the file itself.
// The first BUSTER_C_DIRECT_DIFFERENTIAL_REPORTS differences, counted in *REPORTED, print each run's first line that
// differs.
static bool c_direct_differential_compare(const char* work, uint32_t file, const char* path, const int* statuses, bool* direct, uint32_t* reported)
{
    char capture[2][512];
    char object[2][512];
    char bails[2][512];
    uint64_t length[2] = { 0, 0 };
    uint64_t bail_length = 0;
    c_direct_differential_names(work, 2u * file, capture[0], object[0], bails[0], sizeof(capture[0]));
    c_direct_differential_names(work, 2u * file + 1u, capture[1], object[1], bails[1], sizeof(capture[1]));
    char* direct_output = c_direct_differential_read(capture[0], &length[0]);
    char* full_output = c_direct_differential_read(capture[1], &length[1]);
    char* bail_log = c_direct_differential_read(bails[0], &bail_length);
    const bool read = direct_output != NULL && full_output != NULL && bail_log != NULL;
    const bool same = read && statuses[0] == statuses[1] && length[0] == length[1] && memcmp(direct_output, full_output, length[0]) == 0;
    *direct = read && WIFEXITED(statuses[0]) && WEXITSTATUS(statuses[0]) == 0 && bail_length == 0;
    if (!same && *reported < BUSTER_C_DIRECT_DIFFERENTIAL_REPORTS)
    {
        fprintf(stderr, "test-direct: DIFF %s: ", path);
        c_direct_differential_print_status("by default it", statuses[0]);
        c_direct_differential_print_status(", with --no-direct it", statuses[1]);
        fprintf(stderr, "%s\n", read ? "" : "; a run's output couldn't be read");
        if (read)
        {
            // Each run's line where the outputs part.
            uint64_t common = 0;
            while (common < length[0] && common < length[1] && direct_output[common] == full_output[common])
            {
                common += 1u;
            }
            while (common > 0 && direct_output[common - 1u] != '\n')
            {
                common -= 1u;
            }
            const char* const outputs[2] = { direct_output, full_output };
            const char* const labels[2] = { "    default", "--no-direct" };
            for (uint32_t side = 0; side < 2u; side += 1u)
            {
                uint64_t end = common;
                while (end < length[side] && end - common < 200u && outputs[side][end] != '\n')
                {
                    end += 1u;
                }
                fprintf(stderr, "    %s| %.*s%s\n", labels[side], (int)(end - common), outputs[side] + common, end < length[side] ? "" : " <end of output>");
            }
        }
        *reported += 1u;
    }
    free(direct_output);
    free(full_output);
    free(bail_log);
    for (uint32_t side = 0; side < 2u; side += 1u)
    {
        unlink(capture[side]);
        unlink(object[side]);
        unlink(bails[side]);
    }
    return same;
}

static int c_direct_differential(int argc, char** argv)
{
    uint32_t jobs = 0;
    uint32_t direct_floor = 0;
    uint32_t roots = 0;
    char** files = NULL;
    uint32_t file_count = 0;
    uint32_t file_capacity = 0;
    bool ok = true;
    for (int i = 0; ok && i < argc; i += 1)
    {
        const bool valued = i + 1 < argc;
        if (valued && strcmp(argv[i], "--jobs") == 0)
        {
            jobs = (uint32_t)strtoul(argv[i + 1], NULL, 10);
            i += 1;
        }
        else if (valued && strcmp(argv[i], "--direct-floor") == 0)
        {
            direct_floor = (uint32_t)strtoul(argv[i + 1], NULL, 10);
            i += 1;
        }
        else if (argv[i][0] == '-')
        {
            fprintf(stderr, "test-direct: --differential takes --jobs N, --direct-floor N and directories, not %s\n", argv[i]);
            ok = false;
        }
        else
        {
            ok = c_direct_differential_collect(argv[i], &files, &file_count, &file_capacity);
            roots += 1u;
        }
    }
    if (ok && (roots == 0 || file_count == 0))
    {
        fprintf(stderr, "test-direct: --differential found no C file to compare\n");
        ok = false;
    }
    if (jobs == 0)
    {
        const char* cores = getenv("CORES");
        const long online = sysconf(_SC_NPROCESSORS_ONLN);
        jobs = cores != NULL && cores[0] != 0 ? (uint32_t)strtoul(cores, NULL, 10) : (uint32_t)(online > 0 ? online : 1);
        jobs = jobs == 0 ? 1u : jobs;
    }
    char self[4096];
    const ssize_t self_length = readlink("/proc/self/exe", self, sizeof(self) - 1u);
    ok = ok && self_length > 0 && (size_t)self_length < sizeof(self) - 1u;
    self[self_length > 0 && (size_t)self_length < sizeof(self) ? self_length : 0] = 0;
    const char* temporary = getenv("TMPDIR");
    char work[512];
    snprintf(work, sizeof(work), "%s/buster-direct-differential.XXXXXX", temporary != NULL && temporary[0] != 0 ? temporary : "/tmp");
    const bool made = ok && mkdtemp(work) != NULL;
    ok = made;
    if (file_count > 1u)
    {
        qsort(files, file_count, sizeof(char*), c_direct_differential_order);
    }

    // Each file's two runs in JOBS workers (c_direct_differential_work), one run at a time each; run R is file R / 2's.
    // A file's comparison follows its second run's result. A worker that ends while it runs a run gives that run its
    // wait status, and another worker takes its place. A write to a worker that ended fails rather than stop this
    // process (SIGPIPE ignored while the runs last).
    const uint32_t run_count = 2u * file_count;
    jobs = jobs < run_count ? jobs : run_count;
    CDirectWorker* workers = calloc(jobs + 1u, sizeof(CDirectWorker));
    struct pollfd* polls = calloc(jobs + 1u, sizeof(struct pollfd));
    int* statuses = calloc(run_count + 1u, sizeof(int));
    uint8_t* ended = calloc(file_count + 1u, 1);
    ok = ok && workers != NULL && polls != NULL && statuses != NULL && ended != NULL;
    struct sigaction ignore = { .sa_handler = SIG_IGN };
    struct sigaction pipe_action;
    const bool ignored = sigaction(SIGPIPE, &ignore, &pipe_action) == 0;
    ok = ok && ignored;
    uint32_t next = 0;
    uint32_t live = 0;
    uint32_t differ = 0;
    uint32_t direct = 0;
    uint32_t reported = 0;
    for (uint32_t w = 0; ok && w < jobs; w += 1u)
    {
        ok = c_direct_differential_fork(workers + w, workers, jobs, self, work, files) && c_direct_differential_give(workers + w, &next, run_count);
        live += (uint32_t)(workers[w].pid > 0);
    }
    while (live > 0)
    {
        for (uint32_t w = 0; w < jobs; w += 1u)
        {
            polls[w] = (struct pollfd){ .fd = workers[w].pid > 0 ? workers[w].results : -1, .events = POLLIN };
        }
        const int ready = poll(polls, jobs, -1);
        if (ready < 0 && errno != EINTR)
        {
            // The workers can't be followed: each is stopped, and ends the run with its status.
            fprintf(stderr, "test-direct: poll: %s\n", strerror(errno));
            ok = false;
            for (uint32_t w = 0; w < jobs; w += 1u)
            {
                if (workers[w].pid > 0)
                {
                    kill(workers[w].pid, SIGKILL);
                    waitpid(workers[w].pid, NULL, 0);
                    workers[w].pid = 0;
                    live -= 1u;
                }
            }
        }
        for (uint32_t w = 0; ready > 0 && w < jobs; w += 1u)
        {
            CDirectWorker* worker = workers + w;
            uint32_t result[2] = { 0, 0 };
            const ssize_t got = worker->pid > 0 && (polls[w].revents & (POLLIN | POLLHUP | POLLERR)) != 0 ? read(worker->results, result, sizeof(result)) : -2;
            uint32_t run = UINT32_MAX;
            int status = 0;
            if (got == (ssize_t)sizeof(result))
            {
                ok = ok && result[0] == worker->run;
                run = worker->run;
                status = (int)result[1];
                worker->run = UINT32_MAX;
                ok = c_direct_differential_give(worker, &next, run_count) && ok;
            }
            else if (got != -2)
            {
                // A short or failed read is no worker's result: it is stopped.
                if (got != 0)
                {
                    kill(worker->pid, SIGKILL);
                    ok = false;
                }
                // The worker ended: its run, if it had one, ends with the worker's status, and another worker takes the
                // runs left.
                int worker_status = 0;
                const pid_t reaped = waitpid(worker->pid, &worker_status, 0);
                ok = ok && reaped == worker->pid && got == 0;
                run = worker->run;
                status = worker_status;
                close(worker->results);
                if (worker->runs >= 0)
                {
                    close(worker->runs);
                }
                *worker = (CDirectWorker){ .runs = -1, .results = -1, .run = UINT32_MAX };
                live -= 1u;
                if (ok && next < run_count)
                {
                    ok = c_direct_differential_fork(worker, workers, jobs, self, work, files) && c_direct_differential_give(worker, &next, run_count);
                    live += (uint32_t)(worker->pid > 0);
                }
            }
            if (run != UINT32_MAX)
            {
                const uint32_t file = run / 2u;
                statuses[run] = status;
                ended[file] += 1u;
                if (ended[file] == 2u)
                {
                    bool compiled = false;
                    differ += (uint32_t)!c_direct_differential_compare(work, file, files[file], statuses + 2u * file, &compiled, &reported);
                    direct += (uint32_t)compiled;
                }
            }
        }
        // Past a failure, the runs given out end and no more are given: each live worker's runs close.
        for (uint32_t w = 0; !ok && w < jobs; w += 1u)
        {
            if (workers[w].runs >= 0)
            {
                close(workers[w].runs);
                workers[w].runs = -1;
            }
        }
        next = ok ? next : run_count;
    }
    if (ignored)
    {
        sigaction(SIGPIPE, &pipe_action, NULL);
    }
    ok = ok && next == run_count;
    free(workers);
    free(polls);
    if (made)
    {
        rmdir(work);
    }
    const bool floor_met = direct >= direct_floor;
    if (ok && differ > 0)
    {
        printf("test-direct: %u of %u C files differ by default from --no-direct (FAILED)\n", differ, file_count);
    }
    else if (ok)
    {
        printf("test-direct: %u C files: by default each exits and prints as with --no-direct; the direct path compiled %u of them itself\n",
               file_count, direct);
    }
    if (ok && !floor_met)
    {
        printf("test-direct: the direct path compiled %u of the files, fewer than --direct-floor %u (FAILED)\n", direct, direct_floor);
    }
    for (uint32_t i = 0; i < file_count; i += 1u)
    {
        free(files[i]);
    }
    free(files);
    free(statuses);
    free(ended);
    return ok && differ == 0 && floor_met ? 0 : 1;
}

// A case's tail that puts its tokens before a file's last 80 bytes, which fast_lex_one lexes, not a window.
#define BUSTER_DIRECT_TEST_TAIL "/* A window lexes the tokens before this comment: more than eighty bytes of the file follow them. */\n"

// #3601's remaining refusals and their valid neighbors are runtime inputs: every refuse-*.c must leave without an
// object, and every valid*.c must emit one with the warnings enabled. Enumerating both directories makes an added
// case take effect without rebuilding; missing, empty or misnamed inputs fail instead of silently dropping coverage.
static bool c_direct_test_strictness(const char* obj_path)
{
    static const char* const roots[] = {
        "tests/direct/strict-types",
        "tests/direct/strict-semantics",
    };
    char** files = NULL;
    uint32_t count = 0;
    uint32_t capacity = 0;
    bool ok = true;
    for (uint32_t i = 0; ok && i < sizeof(roots) / sizeof(roots[0]); i += 1)
    {
        const uint32_t before = count;
        ok = c_direct_differential_collect(roots[i], &files, &count, &capacity) && count > before;
    }
    if (ok)
    {
        qsort(files, count, sizeof(char*), c_direct_differential_order);
    }
    uint32_t accepted[2] = { 0, 0 };
    uint32_t refused[2] = { 0, 0 };
    bool qualified = false;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const char* name = strrchr(files[i], '/');
        name = name != NULL ? name + 1 : files[i];
        const bool refuse = strncmp(name, "refuse-", 7) == 0;
        const bool valid = strcmp(name, "valid.c") == 0 || strncmp(name, "valid-", 6) == 0;
        const bool execute = strcmp(name, "valid-qualified-members.c") == 0;
        const uint32_t suite = (uint32_t)(strncmp(files[i], roots[0], strlen(roots[0])) != 0);
        uint64_t length = 0;
        char* source = c_direct_differential_read(files[i], &length);
        bool matched = (refuse || valid) && source != NULL && length != 0 && strlen(source) == length;
        unlink(obj_path);
        if (matched)
        {
            matched = c_direct_test_compile_source_with(source, obj_path, refuse ? 1 : 0, NULL, 0, execute, NULL, NULL, NULL,
                                                         NULL, NULL, 0, (CDirectTestMode){ .warnings = true });
        }
#if !__has_feature(memory_sanitizer)
        if (matched && execute)
        {
            typedef int (*CDirectStrictnessRun)(void);
            void* mapping = NULL;
            size_t mapped = 0;
            const CDirectStrictnessRun run = (CDirectStrictnessRun)(uintptr_t)c_direct_test_code(obj_path, "direct_strictness_run", &mapping, &mapped);
            matched = run != NULL && run() == 63;
            if (mapping != NULL)
            {
                munmap(mapping, mapped);
            }
        }
#endif
        accepted[suite] += (uint32_t)(matched && valid);
        refused[suite] += (uint32_t)(matched && refuse);
        qualified |= matched && execute;
        if (!matched)
        {
            fprintf(stderr, "test-direct: strictness fixture %s\n", files[i]);
        }
        ok = matched && ok;
        unlink(obj_path);
        free(source);
        free(files[i]);
    }
    free(files);
    return ok && accepted[0] != 0 && accepted[1] != 0 && refused[0] != 0 && refused[1] != 0 && qualified;
}

// A #line's or a line marker's text, and the __LINE__ values its constants take, or none where the unit leaves.
typedef struct CDirectLineCase CDirectLineCase;
struct CDirectLineCase
{
    const char* text;
    int32_t lines[2];
    uint32_t count;
};

// #line's and a line marker's number (#3608): the line after the number's own is the number, as clang and the full
// pipeline number it, and each line the directive goes on past that one counts: a comment over lines, a splice after
// the number, carriage returns before newlines. A splice right before the number leaves, since clang's token starts at
// its backslash, a line earlier; one with a blank after it doesn't. Each text after 0 to 139 blanks on a line of
// their own, which meet the window's blocks at each place, and with and without a tail: a window's reader and
// fast_lex_one's. The lines before don't move the values.
static bool c_direct_test_line_directives(const char* obj_path)
{
    static const CDirectLineCase cases[] = {
        { "#line 20\nconst int a = __LINE__;\nconst int b = __LINE__;\n", { 20, 21 }, 2 },
        { "# 10\nconst int a = __LINE__;\nconst int b = __LINE__;\n", { 10, 11 }, 2 },
        { "#line 20 // c\nconst int a = __LINE__;\n", { 20 }, 1 },
        { "#line 20 /* c\n d */\nconst int a = __LINE__;\n", { 21 }, 1 },
        { "# 20 /* c\n d */\nconst int a = __LINE__;\n", { 21 }, 1 },
        { "#line 20 /* a\nb\nc */ /* d\n */\nconst int a = __LINE__;\nconst int b = __LINE__;\n", { 23, 24 }, 2 },
        { "#line 20 /* c\r\n d */\r\nconst int a = __LINE__;\r\n", { 21 }, 1 },
        { "#line 9 \\\n\nconst int a = __LINE__;\n", { 10 }, 1 },
        { "#line 20 \\\r\n\r\nconst int a = __LINE__;\n", { 21 }, 1 },
        { "#line 20 \\\n\\\n\nconst int a = __LINE__;\nconst int b = __LINE__;\n", { 22, 23 }, 2 },
        { "#line 20 \\\n/* c\n */\nconst int a = __LINE__;\n", { 22 }, 1 },
        { "#line 20 \\\n // c\nconst int a = __LINE__;\n", { 21 }, 1 },
        { "#line 5 /*\n*/ /*\n*/\n#line 40 /*\n*/\nconst int a = __LINE__;\n", { 41 }, 1 },
        { "#line /* c\n */ 20\nconst int a = __LINE__;\n", { 20 }, 1 },
        { "# /* c\n */ 20\nconst int a = __LINE__;\n", { 20 }, 1 },
        { "#line \\\n 20\nconst int a = __LINE__;\n", { 20 }, 1 },
        { "#line \\\n20\nconst int a = __LINE__;\n", { 0 }, 0 },
        { "# \\\n20\nconst int a = __LINE__;\n", { 0 }, 0 },
        { "#line \\\r\n20\nconst int a = __LINE__;\n", { 0 }, 0 },
    };
    bool ok = true;
    for (uint32_t i = 0; ok && i < (uint32_t)(sizeof(cases) / sizeof(cases[0])); i += 1)
    {
        for (uint32_t k = 0; ok && k < 280u; k += 1)
        {
            char source[512];
            snprintf(source, sizeof(source), "%*s\n%s%s", (int)(k >> 1), "", cases[i].text, (k & 1u) != 0 ? BUSTER_DIRECT_TEST_TAIL : "");
            const int expected_status = cases[i].count != 0 ? 0 : 1;
            const size_t bytes = (size_t)cases[i].count * sizeof(cases[i].lines[0]);
            ok = c_direct_test_compile_source_with(source, obj_path, expected_status, NULL, 0, false, NULL, NULL, NULL, NULL,
                                                   cases[i].count != 0 ? cases[i].lines : NULL, bytes, (CDirectTestMode){ 0 });
            if (!ok)
            {
                fprintf(stderr, "test-direct: line directive case %u after %u blanks, %s a tail\n", i, k >> 1, (k & 1u) != 0 ? "with" : "without");
            }
        }
    }
    return ok;
}

// A for's or a while's lone `;` body that the full pipeline's -Wempty-body leaves quiet compiles on the direct path with
// the warnings' checks on (#3667; the forms it warns are bail_cases'): a `;` on another line than the `)`; a loop that
// is a label's, a case's, an else's, an if's or another loop's statement, or its block's last; a next statement at or
// before the keyword's column, in bytes (tabs, a two-byte character in a comment before the keyword, code before it,
// a header over lines, a #line); a macro's call in the header, a compound literal, a statement a macro starts, an
// assert reduced to its `;` (fast_pp_window_macro), a #define, #else or #endif between; a short text's (fast_lex_one's)
// and carriage returns before newlines; character constants and a string with a header's marks, a header past 64 bytes,
// a comment in one (fast_cc_raw_loop's), a division, macros in one. The forms it warns compile under -w, and from a
// system header; a user header's leave.
static bool c_direct_test_empty_loop_bodies(const char* obj_path)
{
    static const char* const quiet[] = {
        "int f(int x)\n{\n    while (x--);\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    while (x--)\n        ;\n        x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    while (x--) /* a\n */ ;\n        x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\nL:  while (x--);\n        x += 1;\n    if (x) goto L;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    switch (x) {\n    case 1:\n        while (x--);\n            x += 1;\n    }\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x, int y)\n{\n    if (y) x = 1;\n    else while (x--);\n        x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x, int y)\n{\n    if (y) while (x--); x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x, int y)\n{\n    while (y--) while (x--);\n        x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "void f(int x)\n{\n    x += 2;\n    while (x--);\n        }\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    if (x) {\n        for (; x; x--);\n    return x;\n    }\n    return 0;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n\twhile (x--);\n\treturn x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n  while (x--);\n\treturn x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n/* \xc3\xa9 */ while (x--);\n         return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    x = 1; while (x--);\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x, int y)\n{\n    while (x-- &&\n           y);\n    x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "#line 100\nint f(int x)\n{\n    while (x--);\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "#define N(a) ((a) + 1)\nint f(int x)\n{\n    for (int i = 0; i < N(x); i++);\n    x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    for (int i = 0; i < (int[]){ 3 }[0]; i++);\n    x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "#define INC(v) ((v) += 1)\nint f(int x)\n{\n    while (x--);\n    INC(x);\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "#define value v_\nint v_;\nint f(int x)\n{\n    while (x--);\n    value = x;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "#define check(x) ((void)0)\nint f(int x)\n{\n    while (x--);\n    check(x);\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    while (x--);\n#define Y 1\n    return x + Y;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n#ifndef NOPE\n    while (x--);\n#else\n    x = 2;\n#endif\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n#ifndef NOPE\n    while (x--);\n#endif\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\r\n{\r\n    while (x--);\r\n    return x;\r\n}\r\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    for (; x; x--);\n    return x;\n}\n",
        "int f(const char* s)\n{\n    for (; *s && *s != ';'; s++);\n    return *s;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(const char* s)\n{\n    while (*s && *s != ')' && *s++ != '\\'');\n    return *s;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int g(const char*);\nint f(int x)\n{\n    while (x-- && g(\"a(b;c\"));\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int a_quite_long_name_for_a_counter, int another_long_name_to_cross_a_step)\n{\n    for (; a_quite_long_name_for_a_counter < "
        "another_long_name_to_cross_a_step; a_quite_long_name_for_a_counter++);\n    return a_quite_long_name_for_a_counter;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    while (x-- /* ) ; */ > 0);\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    for (; x / 2 > 0; x--);\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "#define LIM(v) ((v) * 2)\n#define ONE 1\nint f(int x, int y)\n{\n    for (x = ONE; x < LIM(y); x++);\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
    };
    bool ok = true;
    for (uint32_t i = 0; i < (uint32_t)(sizeof(quiet) / sizeof(quiet[0])); i += 1)
    {
        const bool taken = c_direct_test_compile_mode(quiet[i], obj_path, 0, NULL, NULL, (CDirectTestMode){ .warnings = true });
        if (!taken)
        {
            fprintf(stderr, "test-direct: a loop's empty body -Wempty-body leaves quiet left the direct path: case %u\n", i);
        }
        ok = ok && taken;
    }
    static const char warned[] = "int f(int x)\n{\n    while (x--);\n        x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL;
    const bool under_w = c_direct_test_compile_mode(warned, obj_path, 0, NULL, NULL, (CDirectTestMode){ 0 });
    // A system header's warning is quiet; a user header's is the full pipeline's.
    char directory[] = "/tmp/buster-direct-loops.XXXXXX";
    const bool made = mkdtemp(directory) != NULL;
    char header[300];
    snprintf(header, sizeof(header), "%s/h.h", directory);
    FILE* const file = made ? fopen(header, "wb") : NULL;
    bool written = file != NULL && fputs("static inline int h(int x)\n{\n    while (x--);\n        x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL, file) >= 0;
    written = (file == NULL || fclose(file) == 0) && written;
    char user[512];
    snprintf(user, sizeof(user), "#include \"%s\"\nint f(int x) { return h(x); }\n", header);
    const char* const directories[] = { directory };
    const bool system_quiet = written && c_direct_test_compile_source_with("#include <h.h>\nint f(int x) { return h(x); }\n", obj_path, 0, directories, 1, false,
                                                                           NULL, NULL, NULL, NULL, NULL, 0, (CDirectTestMode){ .warnings = true });
    const bool user_left = written && c_direct_test_compile_mode(user, obj_path, 1, NULL, NULL, (CDirectTestMode){ .warnings = true });
    unlink(header);
    if (made)
    {
        rmdir(directory);
    }
    if (!under_w || !system_quiet || !user_left)
    {
        fprintf(stderr, "test-direct: a loop's empty body left the direct path under -w (%d) or from a system header (%d), or stayed from a user's (%d)\n",
                !under_w, !system_quiet, !user_left);
    }
    return ok && under_w && system_quiet && user_left;
}

typedef int (*CDirectTestSelect)(int);
typedef int (*CDirectTestPointerCompare)(int (*)(int));
typedef int (*CDirectTestPointerEqual)(void*, int (*)(int));
typedef long (*CDirectTestExtensionCast)(int);

#if !__has_feature(memory_sanitizer)
// A function whose address the comparisons' code is given (the code runs outside MemorySanitizer's builds alone).
static int c_direct_test_identity(int x)
{
    return x;
}
#endif

// What Lua 5.4.8's units left the direct path for (#3592), as the full pipeline has them, with the warnings' checks on:
// - A function declared noreturn (GNU's attribute, from its specifiers or its own declarator, or _Noreturn, in any
//   declaration so far) is defined where its body's end can't be reached: every path ends in a call of a noreturn
//   function that is its statement's whole expression, or of __builtin_unreachable, an infinite loop or a goto. Such a
//   call ends a non-void function's path too. A return in one, a body whose end may be reached (in a definition without
//   the attribute after a declaration with it as well, which main's direct path compiled quietly), and a call that isn't
//   the statement's whole (a cast's, sizeof's, a conditional's, a function pointer's, a shadowed name's, a declarator
//   after the attributed one) leave; under -w the warnings don't count.
// - A function pointer compared for equality with a pointer to void (`f != NULL`); relational comparisons and a
//   conditional's arms leave.
// - `__extension__` before a parenthesized cast, `(__extension__ (T)(p))`, or a declaration; before a type name
//   (`(__extension__ long) x`) it is the full pipeline's error.
static bool c_direct_test_noreturn(const char* obj_path)
{
    static const char* const taken[] = {
        "void abort(void) __attribute__((__noreturn__));\nvoid __attribute__((noreturn)) f(int x) { if (x) abort(); else abort(); }\n",
        "void abort(void) __attribute__((__noreturn__));\n__attribute__((noreturn)) void f(void);\nvoid f(void) { abort(); }\n",
        "void g(void) __attribute__((noreturn));\nstatic void __attribute__((noreturn)) f(int x) { x += 1; g(); }\nvoid h(void) { f(1); }\n",
        "_Noreturn void f(void) { for (;;) ; }\n",
        "__attribute__((noreturn)) void f(void) { L: goto L; }\n",
        "void abort(void) __attribute__((__noreturn__));\nint f(int x) { if (x) return 1; abort(); }\n",
        "void abort(void) __attribute__((__noreturn__));\nint f(int x) { switch (x) { case 1: return 1; default: abort(); } }\n",
        "int f(int x) { if (x) return 1; __builtin_unreachable(); }\n",
        "__attribute__((noreturn)) void h(void), g(void);\nint f(int x) { if (x) return 1; g(); }\n",
        "void * __attribute__((noreturn)) g(void);\nint f(int x) { if (x) return 1; g(); }\n",
        "__attribute__((noreturn)) void g(void);\nvoid g(void);\nint f(int x) { if (x) return 1; g(); }\n",
        "__attribute__((noreturn)) void g(int);\nint k(int);\nint f(int x) { if (x) return 1; g(k(x)); }\n",
        "__attribute__((noreturn)) int g(void);\nint f(int x) { if (x) return 1; int y = g(); }\n",
        "typedef int (*F)(int);\nint f(F g) { return g != ((void *)0); }\nint h(F g, const void *p) { return p == g; }\n",
        "typedef int (*F)(int);\nvoid *d(void *, const char *);\nF f(void *l) { F g = (__extension__ (F)(d(l, \"x\"))); return g; }\n",
        "long f(int x) { __extension__ long long v = x; for (__extension__ int i = 0; i < 2; i++) v += i; return (long)v; }\n",
    };
    static const char* const left[] = {
        "void abort(void) __attribute__((__noreturn__));\n__attribute__((noreturn)) void f(int x) { if (x) abort(); }\n",
        "__attribute__((noreturn)) void f(void) { return; }\n",
        "void abort(void) __attribute__((__noreturn__));\n__attribute__((noreturn)) void f(void) { if (0) return; abort(); }\n",
        "__attribute__((noreturn)) void f(void);\nvoid f(void) { }\n",
        "void abort(void) __attribute__((__noreturn__));\n_Noreturn void f(int x) { if (x) abort(); }\n",
        "__attribute__((noreturn)) int g(void);\nint f(int x) { if (x) return 1; (void)sizeof(g()); }\n",
        "__attribute__((noreturn)) void g(void);\nint f(int x) { if (x) return 1; if (0) g(); }\n",
        "__attribute__((noreturn)) void g(void);\nint f(int x) { if (x) goto L; g(); L: ; }\n",
        "__attribute__((noreturn)) void g(void);\nint f(int x) { if (x) return 1; x > 1 ? g() : (void)0; }\n",
        "__attribute__((noreturn)) int g(void);\nint f(int x) { if (x) return 1; (void)(x > 1 && g()); }\n",
        "void (*g)(void);\nint f(int x) { if (x) return 1; g(); }\n",
        "__attribute__((noreturn)) void g(void);\nint f(int x, void (*g)(void)) { if (x) return 1; g(); }\n",
        "void h(void), __attribute__((noreturn)) g(void);\nint f(int x) { if (x) return 1; h(); }\n",
        "void g(void);\nint f(int x) { if (x) return 1; g(); }\n__attribute__((noreturn)) void g(void);\n",
        "typedef int (*F)(int);\nint f(F g, void *p) { return g < p; }\n",
        "typedef int (*F)(int);\nvoid *f(int c, F g, void *p) { return c ? g : p; }\n",
        "long long f(int x) { return (__extension__ long long) x; }\n",
        "int f(void) { return (int)sizeof (__extension__ int); }\n",
        "typedef int T;\nint f(void) { return (__extension__ T) 1; }\n",
    };
    bool ok = true;
    for (uint32_t i = 0; i < (uint32_t)(sizeof(taken) / sizeof(taken[0])); i += 1)
    {
        const bool compiled = c_direct_test_compile_mode(taken[i], obj_path, 0, NULL, NULL, (CDirectTestMode){ .warnings = true });
        if (!compiled)
        {
            fprintf(stderr, "test-direct: a form the full pipeline takes quietly left the direct path: %s", taken[i]);
        }
        ok = ok && compiled;
    }
    for (uint32_t i = 0; i < (uint32_t)(sizeof(left) / sizeof(left[0])); i += 1)
    {
        const bool refused = c_direct_test_compile_mode(left[i], obj_path, 1, NULL, NULL, (CDirectTestMode){ .warnings = true });
        if (!refused)
        {
            fprintf(stderr, "test-direct: a form the full pipeline diagnoses took the direct path: %s", left[i]);
        }
        ok = ok && refused;
    }
    // Under -w the noreturn warnings don't count.
    ok = ok && c_direct_test_compile_mode(left[0], obj_path, 0, NULL, NULL, (CDirectTestMode){ 0 }) &&
         c_direct_test_compile_mode(left[2], obj_path, 0, NULL, NULL, (CDirectTestMode){ 0 });
    // And the code: a non-void function's live path past a path __builtin_unreachable ends (a call of a function would
    // be a relocation c_direct_test_code doesn't take), the comparisons and the cast.
    static const char source[] =
        "int t_select(int x) { if (x) return x + 1; __builtin_unreachable(); }\n"
        "int t_compare(int (*f)(int)) { return f != ((void *)0); }\n"
        "int t_equal(void *p, int (*f)(int)) { return p == f; }\n"
        "long t_cast(int x) { return (__extension__ (long)(x)) + 1; }\n";
    bool ran = c_direct_test_compile_source_keep(source, obj_path, NULL, 0, NULL, NULL, NULL);
#if !__has_feature(memory_sanitizer)
    static const char* const names[] = { "t_select", "t_compare", "t_equal", "t_cast" };
    enum { count = sizeof(names) / sizeof(names[0]) };
    void* mappings[count] = { 0 };
    size_t mapped[count] = { 0 };
    const void* code[count] = { 0 };
    for (uint32_t i = 0; ran && i < (uint32_t)count; i += 1)
    {
        code[i] = c_direct_test_code(obj_path, names[i], mappings + i, mapped + i);
        ran = code[i] != NULL;
    }
    ran = ran && ((CDirectTestSelect)(uintptr_t)code[0])(4) == 5 && ((CDirectTestPointerCompare)(uintptr_t)code[1])(NULL) == 0 &&
          ((CDirectTestPointerCompare)(uintptr_t)code[1])(c_direct_test_identity) == 1 &&
          ((CDirectTestPointerEqual)(uintptr_t)code[2])((void*)(uintptr_t)c_direct_test_identity, c_direct_test_identity) == 1 &&
          ((CDirectTestPointerEqual)(uintptr_t)code[2])(NULL, c_direct_test_identity) == 0 && ((CDirectTestExtensionCast)(uintptr_t)code[3])(-3) == -2;
    for (uint32_t i = 0; i < (uint32_t)count; i += 1)
    {
        if (mappings[i] != NULL)
        {
            munmap(mappings[i], mapped[i]);
        }
    }
#endif
    unlink(obj_path);
    if (!ran)
    {
        fprintf(stderr, "test-direct: a noreturn call's path, a function pointer's comparison or an __extension__ cast compiled wrong\n");
    }
    return ok && ran;
}

// #3703: every form c_direct's emitter writes, at each register, size, displacement and immediate that changes its
// bytes, into OBJ; then the label fixups' patch. Bounded to well under the text's capacity (about 600 KB).
static void c_direct_test_emit_forms(FastObj* obj, const uint32_t* syms, uint32_t sym_count)
{
    static const int32_t disps[] = { 0, 1, -1, 127, -128, 128, -129, 0x12345, -0x12345, INT32_MAX, INT32_MIN };
    static const uint32_t sizes[] = { 1, 2, 4, 8 };
    static const int32_t imms[] = { 0, 1, -1, 127, -128, 128, -129, INT32_MAX, INT32_MIN };
    static const uint64_t wide[] = {
        UINT64_C(0),
        UINT64_C(1),
        UINT64_C(0x7fffffff),
        UINT64_C(0x80000000),
        UINT64_C(0xffffffff),
        UINT64_C(0x100000000),
        UINT64_MAX,
        UINT64_C(0xffffffff80000000),
        UINT64_C(0xffffffff7fffffff),
        UINT64_C(0x123456789abcdef0),
    };
    static const uint8_t alu_ops[] = { 0x01u, 0x09u, 0x11u, 0x19u, 0x21u, 0x29u, 0x31u, 0x39u, 0x85u };
    static const uint8_t sse_ops[] = { 0x10u, 0x58u, 0x5cu, 0x59u, 0x5eu };
    static const int64_t addends[] = { 0, 8, -8, INT64_C(0x80000000), -INT64_C(0x80000001) };
    const uint32_t disp_count = (uint32_t)(sizeof(disps) / sizeof(disps[0]));
    const uint32_t imm_count = (uint32_t)(sizeof(imms) / sizeof(imms[0]));
    for (uint32_t r = 0; r < 16u; r += 1)
    {
        for (uint32_t b = 0; b < 16u; b += 1)
        {
            for (uint32_t d = 0; d < disp_count; d += 1)
            {
                for (uint32_t z = 0; z < 4u; z += 1)
                {
                    x86_load(obj, r, b, disps[d], sizes[z], false);
                    x86_load(obj, r, b, disps[d], sizes[z], true);
                    x86_store(obj, b, disps[d], r, sizes[z]);
                }
                x86_lea(obj, r, b, disps[d]);
            }
            x86_mov_rr(obj, false, r, b);
            x86_mov_rr(obj, true, r, b);
            for (uint32_t o = 0; o < sizeof(alu_ops); o += 1)
            {
                x86_alu_rr(obj, false, alu_ops[o], r, b);
                x86_alu_rr(obj, true, alu_ops[o], r, b);
            }
            x86_imul_rr(obj, false, r, b);
            x86_imul_rr(obj, true, r, b);
            x86_imul_rri(obj, false, r, b, 3);
            x86_imul_rri(obj, true, r, b, 1000);
            x86_shld_ri(obj, r, b, 7u);
            x86_shrd_ri(obj, r, b, 9u);
            for (uint32_t from = 1u; from <= 8u; from *= 2u)
            {
                x86_extend(obj, r, b, from, false);
                x86_extend(obj, r, b, from, true);
            }
            for (uint32_t o = 0; o < sizeof(sse_ops); o += 1)
            {
                x86_sse_rr(obj, false, sse_ops[o], r, b);
                x86_sse_rr(obj, true, sse_ops[o], r, b);
            }
            x86_ucomis(obj, false, r, b);
            x86_ucomis(obj, true, r, b);
            x86_cvtss2sd(obj, r, b);
            x86_cvtsd2ss(obj, r, b);
            for (uint32_t w = 0; w < 2u; w += 1)
            {
                x86_cvtsi2fp(obj, false, w != 0, r, b);
                x86_cvtsi2fp(obj, true, w != 0, r, b);
                x86_cvttfp2si(obj, false, w != 0, r, b);
                x86_cvttfp2si(obj, true, w != 0, r, b);
                x86_mov_xmm_gpr(obj, w != 0, true, r, b);
                x86_mov_xmm_gpr(obj, w != 0, false, r, b);
                x86_bsr(obj, w != 0, r, b);
                x86_bsf(obj, w != 0, r, b);
                x86_popcnt(obj, w != 0, r, b);
            }
            if (b != FREG_RSP)
            {
                x86_movsxd_sib4(obj, r, (r + 3u) & 15u, b);
                for (uint32_t scale = 0; scale < 4u; scale += 1)
                {
                    x86_lea_sib(obj, r, (r + 5u) & 15u, b, scale, disps[(r + b + scale) % disp_count]);
                }
            }
        }
        for (uint32_t b = 0; b < 16u; b += 1)
        {
            for (uint32_t d = 0; d < disp_count; d += 1)
            {
                x86_sse_load(obj, false, r, b, disps[d]);
                x86_sse_load(obj, true, r, b, disps[d]);
                x86_sse_store(obj, false, b, disps[d], r);
                x86_sse_store(obj, true, b, disps[d], r);
            }
        }
        for (uint32_t d = 0; d < disp_count; d += 1)
        {
            for (uint32_t z = 0; z < 4u; z += 1)
            {
                for (uint32_t i = 0; i < imm_count; i += 1)
                {
                    x86_store_imm(obj, r, disps[d], imms[i], sizes[z]);
                }
            }
        }
        for (uint32_t w = 0; w < 2u; w += 1)
        {
            for (uint32_t i = 0; i < sizeof(wide) / sizeof(wide[0]); i += 1)
            {
                x86_mov_ri(obj, w != 0, r, wide[i]);
            }
            for (uint32_t ext = 0; ext < 8u; ext += 1)
            {
                for (uint32_t i = 0; i < imm_count; i += 1)
                {
                    x86_alu_ri(obj, w != 0, (uint8_t)ext, r, imms[i]);
                }
                x86_f7(obj, w != 0, (uint8_t)ext, r);
                x86_shift_cl(obj, w != 0, (uint8_t)ext, r);
                x86_shift_ri(obj, w != 0, (uint8_t)ext, r, 1u);
                x86_shift_ri(obj, w != 0, (uint8_t)ext, r, 31u);
                x86_shift_ri(obj, w != 0, (uint8_t)ext, r, 63u);
            }
            x86_bswap(obj, w != 0, r);
        }
        for (uint32_t cc = 0; cc < 16u; cc += 1)
        {
            x86_setcc_zext(obj, cc, r);
        }
        x86_push(obj, r);
        x86_pop(obj, r);
        x86_call_reg(obj, r);
        x86_jmp_reg(obj, r);
        x86_test_r8(obj, r);
        x86_sse_zero(obj, r);
        x86_mem_disp(obj, r, (r * 7u) & 15u, disps[r % disp_count]);
        x86_rex(obj, (r & 1u) != 0, r, (r * 5u) & 15u, (r * 3u) & 15u, (r & 2u) != 0);
        for (uint32_t s = 0; s < sym_count; s += 1)
        {
            for (uint32_t a = 0; a < sizeof(addends) / sizeof(addends[0]); a += 1)
            {
                x86_lea_sym(obj, r, syms[s], addends[a]);
            }
            x86_sse_load_rip(obj, (r & 1u) != 0, r, syms[s], (int64_t)r * 8);
            x86_sse_xor_rip(obj, (r & 1u) == 0, r, syms[s], -(int64_t)r);
            x86_mem_rip(obj, r, syms[s], R_X86_64_PC32, (int64_t)s);
        }
    }
    // The frame's forms (a constant rbp base, which the emitters encode from templates), and a varying base, at every
    // size the templates have and past them.
    for (uint32_t r = 0; r < 16u; r += 1)
    {
        for (uint32_t d = 0; d < disp_count; d += 1)
        {
            for (uint32_t size = 0; size <= 17u; size += 1)
            {
                x86_load(obj, r, FREG_RBP, disps[d], size, false);
                x86_load(obj, r, FREG_RBP, disps[d], size, true);
                x86_store(obj, FREG_RBP, disps[d], r, size);
                x86_load(obj, r, (r + d) & 15u, disps[d], size, (size & 1u) != 0);
                x86_store(obj, (r + d + 3u) & 15u, disps[d], r, size);
            }
            x86_lea(obj, r, FREG_RBP, disps[d]);
        }
    }
    for (uint32_t s = 0; s < sym_count; s += 1)
    {
        x86_call_sym(obj, syms[s]);
    }
    x86_ret(obj);
    x86_leave(obj);
    x86_cdq(obj);
    x86_cqo(obj);
    x86_rep_movsb(obj);
    x86_rep_stosb(obj);
    x86_ud2(obj);
    x86_u8(obj, 0xa5u);
    x86_u16(obj, 0xbeefu);
    x86_u32(obj, 0xdeadbeefu);
    x86_u64(obj, UINT64_C(0x0123456789abcdef));
    // Jumps to labels bound before and after them, patched as a function's end patches them.
    const uint32_t first = fast_label_new(obj);
    fast_label_bind(obj, first);
    const uint32_t later = fast_label_new(obj);
    for (uint32_t cc = 0; cc < 16u; cc += 1)
    {
        x86_jcc_label(obj, cc, (cc & 1u) != 0 ? first : later);
        x86_jmp_label(obj, (cc & 2u) != 0 ? later : first);
    }
    x86_ret(obj);
    fast_label_bind(obj, later);
    fast_obj_patch_func_jumps(obj);
}

// The forms' hash (FNV-1a, 64 bits) over the text and its relocations, in a PIC object and in one without, with symbols
// of each kind lea_sym tells apart: undefined, defined with default visibility, hidden, local, a section's, weak.
static uint64_t c_direct_test_emit_hash(void)
{
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    FastArena arena;
    const bool made = fast_arena_init(&arena, UINT64_C(32) * 1024u * 1024u, true);
    bool ok = made;
    for (uint32_t pic = 0; pic < 2u && ok; pic += 1)
    {
        FastObj* obj = (FastObj*)fast_arena_alloc(&arena, sizeof(FastObj), 64);
        ok = obj != NULL && fast_obj_init(obj, &arena, pic != 0, NULL);
        if (ok)
        {
            // (A sink's symbols have no names; what lea_sym reads is their binding, visibility, type and section.)
            uint32_t syms[6];
            syms[0] = fast_obj_add_sym(obj, BUSTER_FOBJ_FILE, 1u, STB_GLOBAL, STT_FUNC);
            syms[1] = fast_obj_add_sym(obj, BUSTER_FOBJ_FILE, 2u, STB_GLOBAL, STT_OBJECT);
            obj->syms[syms[1]].section = FSEC_DATA;
            syms[2] = fast_obj_add_sym(obj, BUSTER_FOBJ_FILE, 3u, STB_GLOBAL, STT_OBJECT);
            obj->syms[syms[2]].section = FSEC_DATA;
            obj->syms[syms[2]].visibility = STV_HIDDEN;
            syms[3] = fast_obj_add_sym(obj, BUSTER_FOBJ_FILE, 4u, STB_LOCAL, STT_OBJECT);
            obj->syms[syms[3]].section = FSEC_BSS;
            syms[4] = obj->sec_sym_rodata;
            syms[5] = fast_obj_add_sym(obj, BUSTER_FOBJ_FILE, 5u, STB_WEAK, STT_FUNC);
            c_direct_test_emit_forms(obj, syms, 6u);
            ok = !obj->overflow;
            const uint8_t* text = obj->text.data;
            const uint32_t length = fast_text_offset(obj, obj->text_at);
            for (uint32_t i = 0; i < length; i += 1)
            {
                hash = (hash ^ text[i]) * UINT64_C(0x100000001b3);
            }
            const uint8_t* relocations = (const uint8_t*)obj->rela_text.data;
            const uint64_t relocation_bytes = (uint64_t)obj->rela_text.count * sizeof(Elf64_Rela);
            for (uint64_t i = 0; i < relocation_bytes; i += 1)
            {
                hash = (hash ^ relocations[i]) * UINT64_C(0x100000001b3);
            }
            hash = (hash ^ length) * UINT64_C(0x100000001b3);
        }
    }
    if (made)
    {
        fast_arena_destroy(&arena);
    }
    return ok ? hash : 0u;
}

// The hash as main's byte-at-a-time emitter wrote the forms (main 96d30523, before #3703 stored an instruction as
// words): an encoding that changes fails here, where the corpus may have no unit with that form.
#define BUSTER_DIRECT_EMIT_FORMS_HASH UINT64_C(0x168de542eaed9d7c)

static bool c_direct_test_emit(void)
{
    const uint64_t hash = c_direct_test_emit_hash();
    const bool ok = hash == BUSTER_DIRECT_EMIT_FORMS_HASH;
    if (!ok)
    {
        fprintf(stderr, "test-direct: the emitter's forms hash to %016llx, not %016llx\n", (unsigned long long)hash, (unsigned long long)BUSTER_DIRECT_EMIT_FORMS_HASH);
    }
    return ok;
}

// #3703, step 5: SOURCE's object by a sink attached to the image and by a sink of its own (c_direct_test_own_sink),
// with PIC or without; the bytes of the first, which the second must be. NULL where either leaves the direct path.
static uint8_t* c_direct_test_sink_objects(const char* source, const char* obj_path, bool pic, size_t* size)
{
    char src_path[256];
    snprintf(src_path, sizeof(src_path), "/tmp/buster_direct_sink_%d.c", (int)getpid());
    static const char predefines[] =
        "#define __x86_64__ 1\n"
        "#define __LP64__ 1\n"
        "#define __STDC__ 1\n"
        "#define __STDC_VERSION__ 201710L\n";
    uint8_t* objects[2] = { NULL, NULL };
    size_t sizes[2] = { 0, 0 };
    FILE* file = fopen(src_path, "wb");
    const size_t length = strlen(source);
    bool ok = file != NULL && fwrite(source, 1, length, file) == length;
    if (file != NULL)
    {
        ok = fclose(file) == 0 && ok;
    }
    for (uint32_t own = 0; own < 2u && ok; own += 1)
    {
        const CDirectRequest request = {
            .input_path = src_path,
            .output_path = obj_path,
            .predefines_text = predefines,
            .predefines_length = (uint32_t)(sizeof(predefines) - 1u),
            .pic = pic,
            .unwind_tables = true,
            .quiet = true,
            .release = true,
        };
        unlink(obj_path);
        c_direct_test_own_sink = own != 0;
        ok = c_direct_try_compile(&request) == 0;
        c_direct_test_own_sink = false;
        objects[own] = ok ? c_direct_test_file(obj_path, &sizes[own]) : NULL;
        ok = objects[own] != NULL;
    }
    ok = ok && sizes[0] == sizes[1] && memcmp(objects[0], objects[1], sizes[0]) == 0;
    unlink(src_path);
    unlink(obj_path);
    free(objects[1]);
    if (!ok)
    {
        free(objects[0]);
        objects[0] = NULL;
    }
    *size = ok ? sizes[0] : 0u;
    return objects[0];
}

// A function of LENGTH bytes in SINK's text, as the compiler lays one out: after the nops to a 16-byte boundary. Its
// start; its bytes are FILL.
static uint32_t c_direct_test_join_function(FastObj* sink, uint32_t length, uint8_t fill)
{
    while ((fast_text_offset(sink, sink->text_at) & 15u) != 0)
    {
        x86_u8(sink, 0x90u);
    }
    const uint32_t start = fast_text_offset(sink, sink->text_at);
    for (uint32_t i = 0; i < length; i += 1)
    {
        x86_u8(sink, fill);
    }
    if (sink->fde_count < sink->fde_cap)
    {
        sink->fdes[sink->fde_count++] = (FastFuncFDE){ .text_off = start, .text_size = length };
    }
    return start;
}

// The join's caller in c_direct_test_join_sinks: the image's symbol of file-scope symbol PAYLOAD (named gPAYLOAD, made
// at its first mention and kept in CONTEXT's table), and a static local's (s.N).
static uint32_t c_direct_test_join_symbol(void* context, FastImage* image, uint32_t kind, uint32_t payload, const FastObjSym* symbol)
{
    uint32_t* made = (uint32_t*)context;
    char name[32];
    uint32_t result = 0;
    if (kind == BUSTER_FOBJ_FILE && payload < 32u)
    {
        if (made[payload] == 0)
        {
            const int length = snprintf(name, sizeof(name), "g%u", payload);
            made[payload] = fast_image_add_sym(image, name, (uint32_t)length, symbol->binding, symbol->type);
        }
        result = made[payload];
    }
    else if (kind == BUSTER_FOBJ_STATIC)
    {
        const int length = snprintf(name, sizeof(name), "s.%u", image->static_locals++);
        result = fast_image_add_sym(image, name, (uint32_t)length, STB_LOCAL, STT_OBJECT);
    }
    return result;
}

static bool c_direct_test_join_rela(const FastRelaBuf* relocations, uint32_t index, uint64_t offset, uint32_t symbol, uint32_t type, int64_t addend)
{
    const Elf64_Rela r = index < relocations->count ? relocations->data[index] : (Elf64_Rela){ 0 };
    return index < relocations->count && r.r_offset == offset && ELF64_R_SYM(r.r_info) == symbol && ELF64_R_TYPE(r.r_info) == type && r.r_addend == addend;
}

static bool c_direct_test_join_place(const FastImage* image, uint32_t symbol, uint32_t section, uint64_t value, uint32_t size)
{
    const FastObjSym* s = image->syms + symbol;
    return symbol < image->sym_count && s->section == section && s->value == value && s->size == size && s->defined == 1u;
}

// #3703, step 5: the join, on three sinks of their own whose fragments alternate as lanes' would: the file scope's
// (sink 0) between bodies compiled on two others, and two bodies of one sink joined in the other order, as bodies
// deferred to the unit's end may be. Every place the join computes is one this test states: each allocation's (at its
// own alignment from where its section stood, over bytes that weren't zero, so that no two fragments move alike), the
// unit's one copy of a constant that two sinks allocated, the strings', the text's parts and their nops (a part
// starts where a fragment doesn't follow the last part in its own sink, though it starts at the offset the other
// sink's part ended at), the unwind records', each symbol's and each relocation's place, symbol and addend; and the
// object written from the parts.
static bool c_direct_test_join_sinks(const char* obj_path)
{
    FastArena arena;
    if (!fast_arena_init(&arena, UINT64_C(48) * 1024u * 1024u, true))
    {
        return false;
    }
    FastImage* image = (FastImage*)fast_arena_alloc(&arena, sizeof(FastImage), 64);
    FastObj* sinks[3] = { NULL, NULL, NULL };
    bool ok = image != NULL && fast_image_init(image, &arena, true, true);
    for (uint32_t i = 0; i < 3u && ok; i += 1)
    {
        sinks[i] = (FastObj*)fast_arena_alloc(&arena, sizeof(FastObj), 64);
        ok = sinks[i] != NULL && fast_obj_init(sinks[i], &arena, true, NULL);
    }
    uint32_t made[32] = { 0 };
    if (ok)
    {
        FastObj* file = sinks[0];
        FastObj* one = sinks[1];
        FastObj* two = sinks[2];
        FastCut end;
        uint8_t* bytes = NULL;
        // The join zeroes the padding it leaves: the image's sections needn't start as zeros.
        memset(image->rodata.data, 0xee, 64);
        memset(image->data.data, 0xee, 64);

        // The file scope before the first body: g10 in .rodata, a string, g11 in .data that points at it.
        const uint32_t g10 = fast_obj_add_sym(file, BUSTER_FOBJ_FILE, 10u, STB_GLOBAL, STT_OBJECT);
        (void)fast_obj_alloc_section(file, FSEC_RODATA, 4u, 4u, &bytes);
        memcpy(bytes, "\xa0\xa1\xa2\xa3", 4);
        fast_obj_define(file, g10, FSEC_RODATA, 0u, 4u);
        const uint32_t ab = fast_obj_add_string_lit(file, "ab", 2u);
        const uint32_t g11 = fast_obj_add_sym(file, BUSTER_FOBJ_FILE, 11u, STB_GLOBAL, STT_OBJECT);
        const uint32_t g11_at = fast_obj_alloc_section(file, FSEC_DATA, 8u, 8u, NULL);
        fast_obj_add_rela(file, &file->rela_data, g11_at, file->sec_sym_rodata_str, R_X86_64_64, (int64_t)ab);
        fast_obj_define(file, g11, FSEC_DATA, g11_at, 8u);
        fast_obj_cut(file, &end);
        fast_join(image, file, &file->cut, &end, c_direct_test_join_symbol, made);
        file->cut = end;

        // The first body, on sink 1: 21 bytes of code; the sign constant, the unit's first; a string; a jump table of
        // two entries; a static local in .data; and the function, g20.
        const uint32_t f1 = c_direct_test_join_function(one, 21u, 0xc1u);
        (void)fast_obj_alloc_section(one, FSEC_RODATA, 16u, 16u, &bytes);
        memset(bytes, 0x11, 16);
        one->allocs[one->alloc_count - 1u].cached = FCACHED_SIGN_F64 + 1u;
        const uint32_t sign_one = fast_obj_anchor(one);
        fast_obj_add_rela(one, &one->rela_text, f1 + 5u, sign_one, R_X86_64_PC32, -4);
        const uint32_t cde = fast_obj_add_string_lit(one, "cde", 3u);
        fast_obj_add_rela(one, &one->rela_text, f1 + 12u, one->sec_sym_rodata_str, R_X86_64_PC32, (int64_t)cde - 4);
        const uint32_t table_at = fast_obj_alloc_section(one, FSEC_RODATA, 8u, 4u, NULL);
        const uint32_t table = fast_obj_anchor(one);
        fast_obj_add_rela(one, &one->rela_text, f1 + 17u, table, R_X86_64_PC32, -4);
        fast_obj_add_rela(one, &one->rela_rodata, table_at, one->sec_sym_text, R_X86_64_PC32, (int64_t)f1 + 3);
        fast_obj_add_rela(one, &one->rela_rodata, table_at + 4u, one->sec_sym_text, R_X86_64_PC32, (int64_t)f1 + 9 + 4);
        const uint32_t s0 = fast_obj_add_sym(one, BUSTER_FOBJ_STATIC, 0u, STB_LOCAL, STT_OBJECT);
        const uint32_t s0_at = fast_obj_alloc_section(one, FSEC_DATA, 4u, 4u, &bytes);
        memcpy(bytes, "\xd0\xd1\xd2\xd3", 4);
        fast_obj_define(one, s0, FSEC_DATA, s0_at, 4u);
        const uint32_t g20_one = fast_obj_add_sym(one, BUSTER_FOBJ_FILE, 20u, STB_GLOBAL, STT_FUNC);
        fast_obj_define(one, g20_one, FSEC_TEXT, f1, 21u);
        fast_obj_cut(one, &end);
        fast_join(image, one, &one->cut, &end, c_direct_test_join_symbol, made);
        one->cut = end;

        // The file scope again: g12, two bytes of .rodata at no alignment; a string; g13 in .data.rel.ro, the first
        // body's address (the file scope's own symbol for g20).
        const uint32_t g12 = fast_obj_add_sym(file, BUSTER_FOBJ_FILE, 12u, STB_GLOBAL, STT_OBJECT);
        const uint32_t g12_at = fast_obj_alloc_section(file, FSEC_RODATA, 2u, 1u, &bytes);
        memcpy(bytes, "\xb0\xb1", 2);
        fast_obj_define(file, g12, FSEC_RODATA, g12_at, 2u);
        (void)fast_obj_add_string_lit(file, "f", 1u);
        const uint32_t g20_file = fast_obj_add_sym(file, BUSTER_FOBJ_FILE, 20u, STB_GLOBAL, STT_FUNC);
        const uint32_t g13 = fast_obj_add_sym(file, BUSTER_FOBJ_FILE, 13u, STB_GLOBAL, STT_OBJECT);
        const uint32_t g13_at = fast_obj_alloc_section(file, FSEC_DATA_REL_RO, 8u, 8u, NULL);
        fast_obj_add_rela(file, &file->rela_data_rel_ro, g13_at, g20_file, R_X86_64_64, 0);
        fast_obj_define(file, g13, FSEC_DATA_REL_RO, g13_at, 8u);
        fast_obj_cut(file, &end);
        fast_join(image, file, &file->cut, &end, c_direct_test_join_symbol, made);
        file->cut = end;

        // The second body, on sink 2, 21 bytes as the first: the sign constant again, which the join drops for the
        // first body's; a constant of its own; a call of the first body; a static local in .bss; and g21.
        const uint32_t f2 = c_direct_test_join_function(two, 21u, 0xc2u);
        (void)fast_obj_alloc_section(two, FSEC_RODATA, 16u, 16u, &bytes);
        memset(bytes, 0x11, 16);
        two->allocs[two->alloc_count - 1u].cached = FCACHED_SIGN_F64 + 1u;
        const uint32_t sign_two = fast_obj_anchor(two);
        fast_obj_add_rela(two, &two->rela_text, f2 + 7u, sign_two, R_X86_64_PC32, -4);
        (void)fast_obj_alloc_section(two, FSEC_RODATA, 4u, 4u, &bytes);
        memcpy(bytes, "\xe0\xe1\xe2\xe3", 4);
        const uint32_t constant = fast_obj_anchor(two);
        fast_obj_add_rela(two, &two->rela_text, f2 + 12u, constant, R_X86_64_PC32, -4);
        const uint32_t g20_two = fast_obj_add_sym(two, BUSTER_FOBJ_FILE, 20u, STB_GLOBAL, STT_FUNC);
        fast_obj_add_rela(two, &two->rela_text, f2 + 17u, g20_two, R_X86_64_PLT32, -4);
        const uint32_t s1 = fast_obj_add_sym(two, BUSTER_FOBJ_STATIC, 0u, STB_LOCAL, STT_OBJECT);
        const uint32_t s1_at = fast_obj_alloc_section(two, FSEC_BSS, 32u, 16u, NULL);
        fast_obj_define(two, s1, FSEC_BSS, s1_at, 32u);
        const uint32_t g21 = fast_obj_add_sym(two, BUSTER_FOBJ_FILE, 21u, STB_GLOBAL, STT_FUNC);
        fast_obj_define(two, g21, FSEC_TEXT, f2, 21u);
        fast_obj_cut(two, &end);
        fast_join(image, two, &two->cut, &end, c_direct_test_join_symbol, made);
        two->cut = end;

        // The third body, on sink 1 after the first, where the second's part ends at the offset it starts at: 10
        // bytes; the sign constant by sink 1's anchor of it; a string; a jump table of one entry; and g22.
        const uint32_t f3 = c_direct_test_join_function(one, 10u, 0xc3u);
        fast_obj_add_rela(one, &one->rela_text, f3 + 2u, sign_one, R_X86_64_PC32, -4);
        const uint32_t gh = fast_obj_add_string_lit(one, "gh", 2u);
        fast_obj_add_rela(one, &one->rela_text, f3 + 6u, one->sec_sym_rodata_str, R_X86_64_PC32, (int64_t)gh - 4);
        const uint32_t second_at = fast_obj_alloc_section(one, FSEC_RODATA, 4u, 4u, NULL);
        const uint32_t second = fast_obj_anchor(one);
        fast_obj_add_rela(one, &one->rela_text, f3 + 8u, second, R_X86_64_PC32, -4);
        fast_obj_add_rela(one, &one->rela_rodata, second_at, one->sec_sym_text, R_X86_64_PC32, (int64_t)f3 + 1);
        const uint32_t g22 = fast_obj_add_sym(one, BUSTER_FOBJ_FILE, 22u, STB_GLOBAL, STT_FUNC);
        fast_obj_define(one, g22, FSEC_TEXT, f3, 10u);
        fast_obj_cut(one, &end);
        fast_join(image, one, &one->cut, &end, c_direct_test_join_symbol, made);
        one->cut = end;

        // Two more bodies on sink 2, the fifth joined before the fourth: 5 bytes with a string, g23; then 7 bytes that
        // call the first body, g24.
        FastCut fourth;
        FastCut fifth;
        const uint32_t f4 = c_direct_test_join_function(two, 5u, 0xc4u);
        const uint32_t ij = fast_obj_add_string_lit(two, "ij", 2u);
        fast_obj_add_rela(two, &two->rela_text, f4 + 1u, two->sec_sym_rodata_str, R_X86_64_PC32, (int64_t)ij - 4);
        const uint32_t g23 = fast_obj_add_sym(two, BUSTER_FOBJ_FILE, 23u, STB_GLOBAL, STT_FUNC);
        fast_obj_define(two, g23, FSEC_TEXT, f4, 5u);
        fast_obj_cut(two, &fourth);
        const uint32_t f5 = c_direct_test_join_function(two, 7u, 0xc5u);
        fast_obj_add_rela(two, &two->rela_text, f5 + 1u, g20_two, R_X86_64_PLT32, -4);
        const uint32_t g24 = fast_obj_add_sym(two, BUSTER_FOBJ_FILE, 24u, STB_GLOBAL, STT_FUNC);
        fast_obj_define(two, g24, FSEC_TEXT, f5, 7u);
        fast_obj_cut(two, &fifth);
        fast_join(image, two, &fourth, &fifth, c_direct_test_join_symbol, made);
        fast_join(image, two, &two->cut, &fourth, c_direct_test_join_symbol, made);
        two->cut = fifth;

        // The unit's end: g14, a tentative definition, in .bss; and a byte in each data section at an alignment past
        // the sections' 16, which the image's sections take.
        const uint32_t g14 = fast_obj_add_sym(file, BUSTER_FOBJ_FILE, 14u, STB_GLOBAL, STT_OBJECT);
        const uint32_t g14_at = fast_obj_alloc_section(file, FSEC_BSS, 8u, 8u, NULL);
        fast_obj_define(file, g14, FSEC_BSS, g14_at, 8u);
        (void)fast_obj_alloc_section(file, FSEC_RODATA, 1u, 64u, NULL);
        (void)fast_obj_alloc_section(file, FSEC_DATA, 1u, 32u, NULL);
        (void)fast_obj_alloc_section(file, FSEC_DATA_REL_RO, 1u, 128u, NULL);
        fast_obj_cut(file, &end);
        fast_join(image, file, &file->cut, &end, c_direct_test_join_symbol, made);
        file->cut = end;

        ok = !image->overflow && f1 == 0u && f2 == 0u && f3 == 32u && f4 == 32u && f5 == 48u && cde == 0u && gh == 4u && ij == 0u &&
             table_at == 16u && second_at == 24u && g12_at == 4u;

        // .rodata: g10 at 0; the sign constant at 16; the first table at 32; g12 at 40; the second body's constant at
        // 44; the second table at 48.
        static const uint8_t rodata[52] = {
            0xa0, 0xa1, 0xa2, 0xa3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
            0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11,
            0, 0, 0, 0, 0, 0, 0, 0, 0xb0, 0xb1, 0, 0, 0xe0, 0xe1, 0xe2, 0xe3,
            0, 0, 0, 0,
        };
        ok = ok && image->rodata.len == 65u && memcmp(image->rodata.data, rodata, 52) == 0 && image->cached[FCACHED_SIGN_F64] == 16u;
        ok = ok && image->rodata_str.len == 15u && memcmp(image->rodata_str.data, "ab\0cde\0f\0gh\0ij", 15) == 0;
        ok = ok && image->data.len == 33u && memcmp(image->data.data, "\0\0\0\0\0\0\0\0\xd0\xd1\xd2\xd3", 12) == 0 && image->data_rel_ro.len == 129u;
        ok = ok && image->bss_size == 40u && image->bss_align == 16u;
        ok = ok && image->rodata_align == 64u && image->data_align == 32u && image->data_rel_ro_align == 128u;

        // .text: the bodies at 0, 32 and 64, then the fifth at 80 and the fourth at 96, in five parts.
        ok = ok && image->part_count == 5u && image->text_len == 101u &&
             image->parts[0].bytes == one->text.data && image->parts[0].offset == 0u && image->parts[0].length == 21u &&
             image->parts[1].bytes == two->text.data && image->parts[1].offset == 32u && image->parts[1].length == 21u &&
             image->parts[2].bytes == one->text.data + 32 && image->parts[2].offset == 64u && image->parts[2].length == 10u &&
             image->parts[3].bytes == two->text.data + 48 && image->parts[3].offset == 80u && image->parts[3].length == 7u &&
             image->parts[4].bytes == two->text.data + 32 && image->parts[4].offset == 96u && image->parts[4].length == 5u;
        static const FastFuncFDE records[5] = { { 0u, 21u }, { 32u, 21u }, { 64u, 10u }, { 80u, 7u }, { 96u, 5u } };
        ok = ok && image->fde_count == 5u && memcmp(image->fdes, records, sizeof(records)) == 0;

        // The symbols, in the unit's order of first mention: g10, g11, s.0, g20, g12, g13, s.1, g21, g22, g24, g23, g14.
        ok = ok && image->sym_count == 19u && image->static_locals == 2u &&
             made[10] == 7u && made[11] == 8u && made[20] == 10u && made[12] == 11u && made[13] == 12u && made[21] == 14u && made[22] == 15u &&
             made[24] == 16u && made[23] == 17u && made[14] == 18u;
        ok = ok && c_direct_test_join_place(image, 7u, FSEC_RODATA, 0u, 4u) && c_direct_test_join_place(image, 8u, FSEC_DATA, 0u, 8u) &&
             c_direct_test_join_place(image, 9u, FSEC_DATA, 8u, 4u) && c_direct_test_join_place(image, 10u, FSEC_TEXT, 0u, 21u) &&
             c_direct_test_join_place(image, 11u, FSEC_RODATA, 40u, 2u) && c_direct_test_join_place(image, 12u, FSEC_DATA_REL_RO, 0u, 8u) &&
             c_direct_test_join_place(image, 13u, FSEC_BSS, 0u, 32u) && c_direct_test_join_place(image, 14u, FSEC_TEXT, 32u, 21u) &&
             c_direct_test_join_place(image, 15u, FSEC_TEXT, 64u, 10u) && c_direct_test_join_place(image, 16u, FSEC_TEXT, 80u, 7u) &&
             c_direct_test_join_place(image, 17u, FSEC_TEXT, 96u, 5u) && c_direct_test_join_place(image, 18u, FSEC_BSS, 32u, 8u);

        // The relocations: an anchor's against its section's symbol with its allocation's place; a string's with its
        // fragment's distance; a table's entries with the text's; a file-scope symbol's against the image's.
        ok = ok && image->rela_text.count == 11u &&
             c_direct_test_join_rela(&image->rela_text, 0, 5u, 2u, R_X86_64_PC32, 16 - 4) &&
             c_direct_test_join_rela(&image->rela_text, 1, 12u, 3u, R_X86_64_PC32, 3 - 4) &&
             c_direct_test_join_rela(&image->rela_text, 2, 17u, 2u, R_X86_64_PC32, 32 - 4) &&
             c_direct_test_join_rela(&image->rela_text, 3, 32u + 7u, 2u, R_X86_64_PC32, 16 - 4) &&
             c_direct_test_join_rela(&image->rela_text, 4, 32u + 12u, 2u, R_X86_64_PC32, 44 - 4) &&
             c_direct_test_join_rela(&image->rela_text, 5, 32u + 17u, 10u, R_X86_64_PLT32, -4) &&
             c_direct_test_join_rela(&image->rela_text, 6, 64u + 2u, 2u, R_X86_64_PC32, 16 - 4) &&
             c_direct_test_join_rela(&image->rela_text, 7, 64u + 6u, 3u, R_X86_64_PC32, 9 - 4) &&
             c_direct_test_join_rela(&image->rela_text, 8, 64u + 8u, 2u, R_X86_64_PC32, 48 - 4) &&
             c_direct_test_join_rela(&image->rela_text, 9, 80u + 1u, 10u, R_X86_64_PLT32, -4) &&
             c_direct_test_join_rela(&image->rela_text, 10, 96u + 1u, 3u, R_X86_64_PC32, 12 - 4);
        ok = ok && image->rela_rodata.count == 3u &&
             c_direct_test_join_rela(&image->rela_rodata, 0, 32u, 1u, R_X86_64_PC32, 3) &&
             c_direct_test_join_rela(&image->rela_rodata, 1, 36u, 1u, R_X86_64_PC32, 9 + 4) &&
             c_direct_test_join_rela(&image->rela_rodata, 2, 48u, 1u, R_X86_64_PC32, 64 + 1);
        ok = ok && image->rela_data.count == 1u && c_direct_test_join_rela(&image->rela_data, 0, 0u, 3u, R_X86_64_64, 0) &&
             image->rela_data_rel_ro.count == 1u && c_direct_test_join_rela(&image->rela_data_rel_ro, 0, 0u, 10u, R_X86_64_64, 0);

        // The object: its text is the parts, with the nops between them.
        unlink(obj_path);
        ok = ok && fast_image_write_elf(image, obj_path);
        size_t size = 0;
        uint8_t* object = ok ? c_direct_test_file(obj_path, &size) : NULL;
        ok = object != NULL;
        if (ok)
        {
            const Elf64_Ehdr* header = (const Elf64_Ehdr*)object;
            const Elf64_Shdr* sections = (const Elf64_Shdr*)(object + header->e_shoff);
            const uint8_t* text = object + sections[FSEC_TEXT].sh_offset;
            ok = sections[FSEC_TEXT].sh_size == 101u && sections[FSEC_RELA_TEXT].sh_offset >= sections[FSEC_TEXT].sh_offset + 101u;
            for (uint32_t i = 0; i < 101u && ok; i += 1)
            {
                const uint8_t expected = i < 21u ? 0xc1u : i < 32u ? 0x90u : i < 53u ? 0xc2u : i < 64u ? 0x90u : i < 74u ? 0xc3u :
                                         i < 80u ? 0x90u : i < 87u ? 0xc5u : i < 96u ? 0x90u : 0xc4u;
                ok = text[i] == expected;
            }
            // Every byte between two sections' bytes is a zero: .rodata at 64, .data at 32 and .data.rel.ro at 128 pad
            // past the writer's 16 bytes of zeros (the merge queue's AddressSanitizer read past them).
            uint64_t covered = sizeof(Elf64_Ehdr);
            for (uint32_t s = 1u; s < FSEC_COUNT && ok; s += 1)
            {
                if (sections[s].sh_type != SHT_NOBITS && sections[s].sh_size != 0u && s != FSEC_TEXT)
                {
                    ok = sections[s].sh_offset >= covered;
                    for (uint64_t at = covered; at < sections[s].sh_offset && ok; at += 1)
                    {
                        ok = object[at] == 0u;
                    }
                    covered = sections[s].sh_offset + sections[s].sh_size;
                }
                else if (s == FSEC_TEXT)
                {
                    covered = sections[s].sh_offset + sections[s].sh_size;
                }
            }
            ok = ok && sections[FSEC_RODATA].sh_offset % 64u == 0u && sections[FSEC_DATA_REL_RO].sh_offset % 128u == 0u;
        }
        free(object);
        unlink(obj_path);
    }
    fast_arena_destroy(&arena);
    return ok;
}

// #3703, step 5: the join of a long fragment, a whole file's bodies from one sink (as one lane's run of them is, and a
// unit's that one sink took in order): 300 functions after another sink's one, which moves them. Each unwind record,
// each function's symbol's place and each relocation (a call of the first sink's function, whose image symbol the
// second sink's symbol takes) is where its own function is. The loops that place them work on eight records at a
// time and on counts past a byte's.
static bool c_direct_test_join_long(void)
{
    FastArena arena;
    if (!fast_arena_init(&arena, UINT64_C(48) * 1024u * 1024u, true))
    {
        return false;
    }
    enum { functions = 300 };
    FastImage* image = (FastImage*)fast_arena_alloc(&arena, sizeof(FastImage), 64);
    FastObj* one = (FastObj*)fast_arena_alloc(&arena, sizeof(FastObj), 64);
    FastObj* two = (FastObj*)fast_arena_alloc(&arena, sizeof(FastObj), 64);
    uint32_t* made = (uint32_t*)fast_arena_alloc(&arena, 32u * sizeof(uint32_t), 64);
    bool ok = image != NULL && one != NULL && two != NULL && made != NULL && fast_image_init(image, &arena, true, true) &&
              fast_obj_init(one, &arena, true, NULL) && fast_obj_init(two, &arena, true, NULL);
    if (ok)
    {
        FastCut end;
        const uint32_t f0 = c_direct_test_join_function(one, 21u, 0xc0u);
        const uint32_t g1 = fast_obj_add_sym(one, BUSTER_FOBJ_FILE, 1u, STB_GLOBAL, STT_FUNC);
        fast_obj_define(one, g1, FSEC_TEXT, f0, 21u);
        // Sink 2's symbols before its first function's: one of the first sink's function, and two it never joins as
        // the image's first, so that its symbols' numbers aren't the image's.
        const uint32_t unused = fast_obj_add_sym(two, BUSTER_FOBJ_FILE, 2u, STB_GLOBAL, STT_FUNC);
        const uint32_t g1_two = fast_obj_add_sym(two, BUSTER_FOBJ_FILE, 1u, STB_GLOBAL, STT_FUNC);
        (void)unused;
        uint32_t statics[functions];
        for (uint32_t i = 0; i < functions; i += 1)
        {
            const uint32_t at = c_direct_test_join_function(two, 5u, (uint8_t)i);
            fast_obj_add_rela(two, &two->rela_text, at + 1u, g1_two, R_X86_64_PLT32, -4);
            statics[i] = fast_obj_add_sym(two, BUSTER_FOBJ_STATIC, 0u, STB_LOCAL, STT_FUNC);
            fast_obj_define(two, statics[i], FSEC_TEXT, at, 5u);
            ok = ok && at == 16u * i;
        }
        fast_obj_cut(one, &end);
        fast_join(image, one, &one->cut, &end, c_direct_test_join_symbol, made);
        one->cut = end;
        fast_obj_cut(two, &end);
        fast_join(image, two, &two->cut, &end, c_direct_test_join_symbol, made);
        two->cut = end;

        // The image: the first function at 0, sink 2's at 32 and every 16 bytes after; symbols g1 (7), g2 (8), then
        // the statics from 9.
        ok = ok && !image->overflow && image->fde_count == functions + 1u && image->rela_text.count == functions &&
             image->sym_count == 9u + functions && made[1] == 7u && made[2] == 8u && image->part_count == 2u && image->parts[1].offset == 32u;
        ok = ok && image->fdes[0].text_off == 0u && image->fdes[0].text_size == 21u;
        for (uint32_t i = 0; i < functions && ok; i += 1)
        {
            const uint32_t at = 32u + 16u * i;
            ok = image->fdes[1u + i].text_off == at && image->fdes[1u + i].text_size == 5u &&
                 c_direct_test_join_rela(&image->rela_text, i, at + 1u, 7u, R_X86_64_PLT32, -4) &&
                 c_direct_test_join_place(image, 9u + i, FSEC_TEXT, at, 5u);
        }
    }
    fast_arena_destroy(&arena);
    return ok;
}

// #3703, step 5: the join. A unit that has every kind of thing the join places (code before and after file-scope data
// in each section, strings, a jump table, constants of the unit's one copy first used in a body that is dropped, static
// locals with relocations, an inline body checked, deferred and emitted, another only checked, a tentative
// definition, a function used before its body) gives the same object by a sink of its own as by the attached one,
// with PIC and without; and its static locals are numbered in the unit's order, the dropped body's not counted.
static bool c_direct_test_join(const char* obj_path)
{
    static const char source[] =
        "typedef unsigned long u64;\n"
        "struct Pair { const char* name; int (*fn)(int); };\n"
        "static int helper(int x);\n"
        "int early(int x) { return helper(x) + 1; }\n"
        "const double scale = 2.5;\n"
        "int counter = 7;\n"
        "int tentative;\n"
        "static const char* const words[] = { \"zero\", \"one\", \"two\" };\n"
        "static inline int twice(int x) { static int twices; twices += 1; return x + x + twices; }\n"
        "static inline int unused(double d) { static int dropped; dropped += 1; return (int)-d + dropped; }\n"
        "static int helper(int x) { static int calls; calls += 1; return twice(x) + calls; }\n"
        "double negate(double d) { return -d; }\n"
        "float negate_float(float f) { return -f; }\n"
        "u64 to_u64(double d) { return (u64)d; }\n"
        "double step(double d) { d++; return d + 1.5; }\n"
        "char marker = 'm';\n"
        "int dense(int x) { switch (x) { case 0: return 10; case 1: return 20; case 2: return 30; case 3: return 40; case 4: return 50; default: return -1; } }\n"
        "long big[4] = { 1, 2, 3, 4 };\n"
        "int table(int i)\n"
        "{\n"
        "    static const int values[] = { 1, 2, 3, 5, 8, 13, 21, 34, 55, 89, 144, 233, 377, 610, 987, 1597, 2584 };\n"
        "    static const struct Pair pairs[] = { { \"early\", early }, { \"dense\", dense } };\n"
        "    return values[i] + pairs[i & 1].fn(i) + words[i % 3][0] + pairs[0].name[1];\n"
        "}\n"
        "double negate_again(double d) { return -d * scale; }\n"
        "int last(int x) { static char buffer[33]; buffer[0] = (char)x; return buffer[0] + counter + tentative + marker + (int)big[x & 3]; }\n";
    bool ok = true;
    for (uint32_t pic = 0; pic < 2u && ok; pic += 1)
    {
        size_t size = 0;
        uint8_t* object = c_direct_test_sink_objects(source, obj_path, pic != 0, &size);
        ok = object != NULL;
        if (ok)
        {
            // The static locals' symbols, in the unit's order: twices is the deferred body's, compiled at the unit's
            // end, and dropped has none.
            static const char* const names[] = { "calls.0", "values.1", "pairs.2", "buffer.3", "twices.4" };
            const Elf64_Ehdr* header = (const Elf64_Ehdr*)object;
            const Elf64_Shdr* sections = (const Elf64_Shdr*)(object + header->e_shoff);
            const Elf64_Sym* symbols = (const Elf64_Sym*)(object + sections[FSEC_SYMTAB].sh_offset);
            const char* strings = (const char*)(object + sections[FSEC_STRTAB].sh_offset);
            const uint32_t count = (uint32_t)(sections[FSEC_SYMTAB].sh_size / sizeof(Elf64_Sym));
            uint32_t found = 0;
            uint32_t dotted = 0;
            for (uint32_t i = 0; i < count; i += 1)
            {
                const char* name = strings + symbols[i].st_name;
                if (strchr(name, '.') != NULL)
                {
                    ok = ok && dotted < 5u && strcmp(name, names[dotted]) == 0;
                    dotted += 1u;
                    found += 1u;
                }
            }
            ok = ok && found == 5u;
            // One sign constant for both negations, 16 bytes at a 16-byte boundary of .rodata, after `scale`.
            ok = ok && sections[FSEC_RODATA].sh_size >= 32u;
        }
        free(object);
    }
    return ok;
}

static int c_direct_unit_tests(void)
{
    char obj_path[256];
    snprintf(obj_path, sizeof(obj_path), "/tmp/buster_direct_test_%d.o", (int)getpid());
    uint32_t passed = 0;
    uint32_t failed = 0;

    static const char* const valid_cases[] = {
        // 1. Nested macro prescan, stringify, token paste, variadic comma elision, unused-param skipping
        "#define INC(x) ((x) + 1)\n"
        "#define ADD(a, b) ((a) + (b))\n"
        "#define PASTE(a, b) a ## b\n"
        "#define STR(x) #x\n"
        "#define IGN(x) ((void)(0))\n"
        "int PASTE(fn_, 1)(int x) { IGN(x > 0 && x < 99); const char* s = STR(hello); return ADD(INC(x), s[0]); }\n",

        // 2. Structs, anonymous unions, bitfields, enum bitfields, designated initializers
        "enum Color { RED = 0, GREEN = 1, BLUE = 2 };\n"
        "struct S { union { int a; unsigned b; }; enum Color c : 3; signed d : 5; int arr[3]; };\n"
        "static struct S gs = { .c = BLUE, .d = -3, .arr = { [2] = 7 } };\n"
        "int read_s(struct S* p) { p->a = 42; return (int)p->c + p->d + gs.arr[2]; }\n",

        // 3. 128-bit integer arithmetic + dense switch jump table + float/double NaN & u64 conversions
        "unsigned long mul128_hi(unsigned long a, unsigned long b) {\n"
        "    __uint128_t p = (__uint128_t)a * (__uint128_t)b;\n"
        "    return (unsigned long)(p >> 64);\n"
        "}\n"
        "int dense_sw(int x) {\n"
        "    switch (x) {\n"
        "        case 0: return 10; case 1: return 20; case 2: return 30;\n"
        "        case 3: return 40; case 4: return 50; case 5: return 60;\n"
        "        default: return -1;\n"
        "    }\n"
        "}\n"
        "int fp_test(double a, double b, unsigned long u) {\n"
        "    double d = (double)u + a * b;\n"
        "    unsigned long r = (unsigned long)d;\n"
        "    return (a == b) + (a < b) + (int)(r & 7u);\n"
        "}\n",

        // 4. Variadic functions, >16B struct pass/return, nested function-pointer declarators, builtins
        "struct Big { long x[4]; };\n"
        "struct Big make_big(struct Big in, int (*cb)(int (*)(void*), void*)) {\n"
        "    __sync_synchronize();\n"
        "    struct Big out = in;\n"
        "    if (cb) { out.x[0] += cb(0, 0); }\n"
        "    return out;\n"
        "}\n"
        "int sum_va(int n, ...) {\n"
        "    __builtin_va_list ap;\n"
        "    __builtin_va_start(ap, n);\n"
        "    int s = 0;\n"
        "    for (int i = 0; i < n; i += 1) { s += __builtin_va_arg(ap, int); }\n"
        "    __builtin_va_end(ap);\n"
        "    return s + __builtin_popcount((unsigned)n);\n"
        "}\n",

        // 5. EFLAGS preservation when comparing/combining/storing lazy comparison results (regression for `0 == (a >= 2)`)
        "struct FlagsBf { unsigned f : 1; unsigned g : 3; };\n"
        "int eflags_order(int x, int y, struct FlagsBf* bf) {\n"
        "    int r = (0 == (x >= 2)) + ((x < y) == (y >= 3)) + (1 != (x <= 0));\n"
        "    bf->f = (x >= 2);\n"
        "    r += (x == y);\n"
        "    return r + (int)bf->f;\n"
        "}\n",

        // 6. -Wunsequenced quiet (#3577): a modification that is the expression's last operator; each modified name once
        // among the tokens; and, compiled again for the log, `&&` sequencing a reuse, a string literal's array, and more
        // than four modifications.
        "int sequenced_next(int v);\n"
        "int sequenced(int x, int* p, int c, int a, int b, int d, int e) {\n"
        "    x = x + 1;\n"
        "    x += x;\n"
        "    *p++ = c;\n"
        "    a = b++;\n"
        "    if ((c = sequenced_next(c)) == 0 && c == sequenced_next(x)) { return 1; }\n"
        "    if ((d = (int)sizeof(\"a string literal\")) == 17 && d) { return d; }\n"
        "    a = b = c = d = e = x;\n"
        "    return a + b + *p;\n"
        "}\n",

        // 7. -Wdangling-else quiet (#3577): the inner if-else in braces, an outer else, as a do's, a for's, a while's or a
        // switch's body or with a label, and in an else arm.
        "int dangling(int a, int b, int n) {\n"
        "    if (a) { if (b) n += 1; else n -= 1; }\n"
        "    if (a) if (b) n += 2; else n -= 2; else n = 0;\n"
        "    if (a) do if (b) n += 3; else n -= 3; while (n < 0);\n"
        "    if (a) for (int i = 0; i < 2; i++) if (b) n += i; else n -= i;\n"
        "    if (a) while (n > 9) if (b) n -= 2; else n -= 1;\n"
        "    if (a) switch (n) case 1: if (b) n++; else n--;\n"
        "    if (a) next: if (b) n += 6; else n -= 6;\n"
        "    if (a) n += 4; else if (b) n += 5; else n -= 5;\n"
        "    return n;\n"
        "}\n",
        // 8. Comparisons -Wtautological-compare and -Wstring-compare leave alone (#3577): two places alike but not one path
        // (another pointer's member, a union's other member, a sum), a float with itself, a string literal inside sizeof,
        // a pointer sum against another pointer.
        "struct S { int a; };\nunion U { int i; int j; };\n"
        "int compared(struct S* p, struct S* q, union U u, int x, double d, const char* cp, int* ip, int* end, unsigned n) {\n"
        "    int r = (p->a == q->a) + (u.i == u.j) + (x == x + 1) + (x + 1 == x) + (d == d);\n"
        "    r += (int)sizeof(x == x) + (int)sizeof(\"a\" == cp) + (ip + n < end) + (p->a < q->a);\n"
        "    return r + (cp != 0);\n"
        "}\n",
        // 9. Switches the full pipeline's -Wswitch-bool leaves alone (#3577): a member, a mask, `|` with an int, an
        // assignment of a call, a conditional of ints, arithmetic over a comparison, a comparison in a call's argument, a
        // cast of one to int.
        "struct T { int op; unsigned char *blob; };\nint g(int);\n"
        "int switched(struct T* t, int n, int c, _Bool b, int i) {\n"
        "    switch (t->op) { case 1: n += 1; }\n"
        "    switch (t->blob[i] & 0x0f) { case 2: n += 2; }\n"
        "    switch (b | n) { case 3: n += 3; }\n"
        "    switch (c = g(n)) { case 4: n += 4; }\n"
        "    switch (c ? n : 0) { case 5: n += 5; }\n"
        "    switch (128 * (c == '$') + n) { case 6: n += 6; }\n"
        "    switch (g(n == 1)) { case 7: n += 7; }\n"
        "    switch ((int)(n == 1)) { case 8: n += 8; }\n"
        "    return n;\n"
        "}\n",
        // 10. A pointer to void under `&` and in sizeof, which the full pipeline's -Wvoid-ptr-dereference leaves alone.
        "void* addressed(void* p) { return &*p; }\nunsigned long measured(void* p) { return sizeof(*p); }\n",
        // 11. Conditionals of pointers the full pipeline's -Wpointer-type-mismatch leaves alone: one to void, one more
        // qualified, a null pointer constant.
        "const int* chosen(int c, int* p, const int* q, void* v) { return c ? p : (c > 1 ? q : (c > 2 ? (const int*)v : (void*)0)); }\n",
        // 12. Packed records the full pipeline's -Waddress-of-packed-member leaves alone: a char member's address, an array
        // member's decay and its element's address, an aligned packed record's aligned member, a read of a misaligned one.
        "struct __attribute__((packed)) P { char c; int i; int arr[2]; };\n"
        "struct __attribute__((packed, aligned(4))) A { int i; int j; };\n"
        "int packed(struct P* p, struct A* a) { char* c = &p->c; int* e = p->arr; int* f = &p->arr[1]; int* j = &a->j; return *c + *e + *f + *j + p->i; }\n",
        // 13. Packed records' layouts as clang's (#3577), which main's direct path laid out otherwise: an aligned(4)
        // before the braces, and a record defined inside a packed one, which isn't packed itself (a static assertion
        // that fails leaves the direct path, and fails this case).
        "struct __attribute__((packed, aligned(4))) Q { char c; int j; };\n"
        "struct R { char c; int j; } __attribute__((packed, aligned(4)));\n"
        "struct __attribute__((packed)) P { char c; struct In { char a; int x; } sub; struct { short s; } anon; };\n"
        "struct X { char c; struct In i; };\n"
        "struct __attribute__((packed)) A { char c; struct { int x; }; };\n"
        "_Static_assert(sizeof(struct Q) == 8 && _Alignof(struct Q) == 4 && sizeof(struct R) == 8 && _Alignof(struct R) == 4, \"aligned\");\n"
        "_Static_assert(sizeof(struct In) == 8 && _Alignof(struct In) == 4 && sizeof(struct X) == 12 && sizeof(struct P) == 11, \"nested\");\n"
        "_Static_assert(sizeof(struct A) == 5 && __builtin_offsetof(struct A, x) == 1, \"anonymous\");\n"
        "int laid(struct P* p, struct X* x) { return p->sub.x + p->anon.s + x->i.x; }\n",
        // 14. Constant indices the full pipeline's -Warray-bounds leaves alone: the end's address, `5[a]`, a member's
        // array (a trailing one or not), a string's terminator, a dead branch's and sizeof's.
        "struct S { int arr[2]; int n; int d[1]; };\nint a[3];\n"
        "int bounded(struct S* s) { int* e = &a[3]; return *e + 2[a] + s->arr[5] + s->d[4] + \"abc\"[3] + (0 ? a[7] : 1) + (int)sizeof(a[9]); }\n",
        // 15. Returns the full pipeline's -Wreturn-stack-address leaves alone: an address a call, `*`, a subscript, a
        // comparison or an assignment takes; a static's, a pointer member's array, a parameter array, a pointer's member.
        "struct T { int b[2]; int n; };\nint* g(int*);\nint* p;\n"
        "int* r1(void) { int x = 0; return g(&x); }\nint r2(void) { int x = 1; return *&x; }\n"
        "int r3(int* q) { int a[2] = { 0, 1 }; return q[&a[1] - a]; }\nint r4(int* q) { int x = 0; return q == &x; }\n"
        "int* r5(void) { int x = 0; return p = &x; }\nint* r6(void) { static int s[2]; return s; }\n"
        "int* r7(struct T* t) { return t->b; }\nint* r8(int a[2]) { return a; }\nint* r9(struct T* t) { return &t->n; }\n",
        // 16. Library calls the full pipeline leaves alone: memcpy's and memset's object sizes, another pointer's, `&p`'s
        // pointer, a multiple, a pointer to void; abs of a short and an int, labs of a long long, fabs of a float.
        "void* memcpy(void*, const void*, unsigned long);\nvoid* memset(void*, int, unsigned long);\n"
        "int abs(int);\nlong labs(long);\ndouble fabs(double);\nstruct S { int a, b; };\n"
        "long sized(int* p, int* q, char* r, void* v, void* w, int n, short h, long long ll, float fl) {\n"
        "    struct S s; int a[4]; memset(&s, 0, sizeof(s)); memset(a, 0, sizeof(a)); memcpy(p, q, sizeof(*p));\n"
        "    memcpy(p, q, sizeof(r)); memcpy(&p, &q, sizeof(p)); memcpy(p, q, n * sizeof(p)); memcpy(v, w, sizeof(v));\n"
        "    return abs(h) + abs(n) + labs(ll) + (long)fabs(fl) + s.a + a[0];\n"
        "}\n",
        // 17. Sizeofs the full pipeline's -Wsizeof-array-decay leaves alone: of a conditional of arrays, an int sum, a
        // comparison with an array, a comma's array on the left.
        "int sized2(int c, int n, int* p) { int a[3] = { 0 }, b[3] = { 0 }; return (int)sizeof(c ? a : b) + (int)sizeof(n + 1) + (int)sizeof(a == p) + (int)sizeof((a, 0)); }\n",
        // 18. Casts the full pipeline's -Wpointer-to-int-cast family leaves alone: a pointer to a long and a _Bool, a long
        // and a constant to a pointer.
        "long casted(void* p, long l) { return (long)p + (_Bool)p + (long)(int*)l + (long)(int*)12; }\n",
        // 18b. Attributes the full pipeline takes quietly where musl's headers put them: returns_twice on setjmp,
        // format_arg on gettext (a string parameter and value, any character type), may_alias on a typedef, a struct,
        // an object and a function.
        "int setjmp_like(void*) __attribute__((__returns_twice__));\nchar* gettext_like(const char*) __attribute__((__format_arg__(1)));\n"
        "unsigned char* bytes_like(char*) __attribute__((format_arg(1)));\ntypedef unsigned long __attribute__((__may_alias__)) Word;\n"
        "struct __attribute__((may_alias)) Alias { int a; };\nint aliased __attribute__((may_alias));\n"
        "Word attributed(const char* s) { return (Word)gettext_like(s) + (Word)bytes_like(0) + (Word)aliased; }\n",
        // 19. Copies the full pipeline's -Wfortify-source leaves alone: into what is left of an array past a constant (its
        // address in a register, spilled for the call), an object's own size, a pointer's, a variable size, a const
        // object's (no constant to it), a string that fits, a member array within its record, and a dead branch's.
        "void* memcpy(void*, const void*, unsigned long);\nvoid* memset(void*, int, unsigned long);\n"
        "char* strcpy(char*, const char*);\nstruct R { char c[4]; int x; };\nchar g[8];\n"
        "int copied(char* p, const char* s, unsigned long n) {\n"
        "    char b[4]; int x; struct R r; const unsigned long k = 8;\n"
        "    memcpy(b + 2, s, 2); memcpy(&x, s, sizeof x); memset(&r, 0, sizeof r); memcpy(p, s, 8); memcpy(b, s, n);\n"
        "    memcpy(b, s, k); strcpy(b, \"abc\"); memcpy(r.c, s, 8); memcpy(g + 6, s, 2); if (0) { memcpy(b, s, 8); }\n"
        "    return b[0] + x + r.x;\n"
        "}\n",
        // 20. What the bit-field, string initializer and -Wparentheses-equality checks leave alone: bit-fields as wide as
        // their types, a string that fills its array but for the null, a macro's grouped comparison, a constant's on the
        // left, a parenthesized `!=`, `!` of one.
        "struct W { _Bool b : 1; int a : 32; };\nchar fit[3] = \"abc\";\n#define IS1(v) ((v) == 1)\n#define ALWAYS(X) (X)\n"
        "int conditions(struct W* w, int x) {\n"
        "    if (IS1(x)) { return 1; } if (ALWAYS(x == 2)) { return 2; } if ((3 == x)) { return 3; } if ((x != 4)) { return 4; }\n"
        "    if (!(x == 5)) { return 5; } return w->a + w->b + fit[0];\n"
        "}\n",
        // 21. Formats the full pipeline's -Wformat family leaves alone: each class's conversion of its own arguments
        // (char, short and _Bool to %d, long to %ld, long long to %lld, an unsigned long to %zu, an enum to %u, strings
        // and arrays of the three char types, pointers, float and double, `*` widths of an int and a char), `%%`,
        // `%m`, a joined and a parenthesized literal, and a non-literal format with arguments; fprintf's, sprintf's and
        // snprintf's.
        "int printf(const char*, ...);\nint fprintf(void*, const char*, ...);\nint sprintf(char*, const char*, ...);\n"
        "int snprintf(char*, unsigned long, const char*, ...);\nenum Pf { PF0 };\n"
        "int formatted(void* o, char c, short h, _Bool b, int i, long l, long long ll, unsigned long z, enum Pf e, const char* s,\n"
        "              unsigned char* us, signed char* ss, void* p, float f, double d, const char* fmt) {\n"
        "    char a[16];\n"
        "    int n = printf(\"%d %hd %hhd %d %ld %lld %zu %u %s %s %s %s %p %p %f %g %e %*d %.*s %% %m\\n\",\n"
        "                   c, h, c, b, l, ll, z, e, s, us, ss, a, p, a, f, d, d, i, i, c, s);\n"
        "    n += fprintf(o, \"%-5d \" \"%+.2f\\n\", i, d) + sprintf(a, (\"%lx\"), z) + snprintf(a, sizeof a, \"%lu\", z);\n"
        "    return n + printf(fmt, i);\n"
        "}\n",
        // 22. Pointers to long and to long long, each converted to its own kind (a const one's, a void pointer's).
        "long long gll;\nlong* glp;\nlong long* gllp = &gll;\n"
        "long kinds(long* p, long long* q, void* v) {\n"
        "    long* a = p; long long* b = q; const long* c = p; const long long* d = &gll; long* e = v; glp = p;\n"
        "    return *a + *b + *c + *d + *e + *gllp;\n"
        "}\n",
        // 23. musl's long double helpers, checked where defined and never emitted: <math.h>'s __islessl (a call of
        // __fpclassifyl, dead arms of float and double, a void cast, a comparison of two), libm.h's fp_barrierl and
        // fp_force_evall, a typedef's, a const local's and a long double parameter's call.
        "int __fpclassifyl(long double);\nunsigned __fb(float);\nunsigned long long __db(double);\nvoid takes(long double);\n"
        "#define ISNAN(x) (sizeof(x) == sizeof(float) ? (__fb(x) & 0x7fffffff) > 0x7f800000 : \\\n"
        "    sizeof(x) == sizeof(double) ? (__db(x) & -1ULL >> 1) > 0x7ffULL << 52 : __fpclassifyl(x) == 0)\n"
        "static inline int __islessl(long double __x, long double __y)\n"
        "{ return !(ISNAN((__x)) ? ((void)(__y), 1) : ISNAN((__y))) && __x < __y; }\n"
        "static inline long double fp_barrierl(long double x) { volatile long double y = x; return y; }\n"
        "static inline void fp_force_evall(long double x) { volatile long double y; y = x; }\n"
        "typedef long double ld;\nstatic inline ld kept(ld a, ld b) { const ld c = a; takes(b); if (a != b) { return c; } return b; }\n"
        "int helpers(int x) { return x + 1; }\n",
        // 24. Mode attributes, on a declarator (glibc's register_t, a member's, a local's) and among the specifiers: an
        // 8-byte mode is long, a 1-byte one a signed char's size, as the asserted sizes and pointers say; and glibc's
        // __cfloat128, whose mode this path doesn't model, unused.
        "typedef int register_t __attribute__ ((__mode__ (__word__)));\ntypedef unsigned int __attribute__((mode(DI))) udi;\n"
        "typedef _Complex float __cfloat128 __attribute__ ((__mode__ (__TC__)));\n"
        "struct M { int a __attribute__((mode(QI))); int b __attribute__((mode(DI))); };\n"
        "_Static_assert(sizeof(register_t) == 8 && sizeof(udi) == 8 && sizeof(struct M) == 16, \"mode sizes\");\n"
        "long moded(register_t r, udi u, struct M* m) { long* p = &r; unsigned long* q = &u; short h __attribute__((mode(HI))) = 7;\n"
        "    _Static_assert(sizeof(h) == 2, \"HI\"); return *p + (long)*q + m->a + m->b + h; }\n",
        // 25. Arrays of unknown size completed by their initializers, each a copy of a typedef's (the asserted sizes):
        // locals, a string's, file-scope objects, and compound literals (musl's `(long[]){s, ns}`).
        "typedef int arr_t[];\ntypedef char str_t[];\narr_t ga = { 1, 2, 3 };\narr_t gb = { 4 };\n"
        "_Static_assert(sizeof(ga) == 12 && sizeof(gb) == 4, \"file scope\");\nlong take(const long* p, char* const* v);\n"
        "long sized(long s, long ns, char* cmd) {\n"
        "    arr_t a = { 1, 2, 3 }; arr_t b = { 1 }; str_t c = \"abcd\"; str_t d = \"ab\"; int e[] = { 5, 6, };\n"
        "    _Static_assert(sizeof(a) == 12 && sizeof(b) == 4 && sizeof(c) == 5 && sizeof(d) == 3 && sizeof(e) == 8, \"locals\");\n"
        "    return take((long[]){ s, ns }, (char*[]){ \"sh\", \"-c\", cmd, 0 }) + a[2] + b[0] + c[3] + d[1] + e[1] +\n"
        "           (long)sizeof((long[]){ 1, 2 });\n"
        "}\n",
    };

    for (uint32_t i = 0; i < sizeof(valid_cases) / sizeof(valid_cases[0]); i += 1)
    {
        uint32_t tlen = 0;
        uint32_t scnt = 0;
        if (c_direct_test_compile_source(valid_cases[i], obj_path, 0, &tlen, &scnt) && tlen > 0 && scnt > 0)
        {
            passed += 1u;
        }
        else
        {
            fprintf(stderr, "test-direct: FAIL valid case %u\n", i);
            failed += 1u;
        }
    }

    // Soundness bailout cases: MUST return 1 and write NOTHING!
    static const char* const bail_cases[] = {
        "#pragma push_macro(\"X\")\nint f(void) { return 0; }\n",
        "#error forced error\n",
        "int f(void) { return undeclared_xyz + 1; }\n",
        "int f(int a, int b) { switch (a) { case 7: switch (b) { case 7: return 1; } case 7: return 2; } return 0; }",
        "int f(void) { done: { done: return 1; } }\n",
        "int f(void) { done: return 1; } int g(void) { goto done; }\n",
        "static inline int leaf(void) { return undeclared_xyz; }\n"
        "static inline int bridge(void) { return leaf(); }\n"
        "int root(void) { return bridge(); }\n",
        "const void* wide_str(void) { return L\"hello\"; }\n",
        // #3577: what the full pipeline diagnoses or compiles otherwise. An initializer over another, and a constant
        // whose value a conversion changes.
        "const unsigned short table[] = { [2] = 77, 0, [0] = 300, 101, 102 };\n",
        "const unsigned short table[] = { 12345678 };\n",
        // An inline body nothing uses is checked; a body is checked in its own scope, before a later declaration.
        "static inline int unused(void) { return undeclared_xyz; }\nint f(void) { return 0; }\n",
        "static inline int early(void) { return later; }\nint later;\nint g(void) { return early(); }\n",
        // Compound literals: an element past the type, one over another, one an aggregate member takes by brace elision,
        // and a designator of more than one member.
        "int f(void) { return (int){ 1, 2 }; }\n",
        "struct P { int y, z; };\nint f(void) { return (struct P){ .z = 1, .z = 2 }.z; }\n",
        "struct S { int x, y; };\nstruct P { struct S s; int z; };\nint f(int a) { return (struct P){ a, a, a }.z; }\n",
        "struct S { int x, y; };\nstruct P { struct S s; int z; };\nint f(void) { return (struct P){ .s.x = 1 }.z; }\n",
        // An object of incomplete type, and a for clause's const object left uninitialized.
        "int f(void) { struct T t; return 0; }\n",
        "int f(int n) { for (const int k; n; n--) { } return n; }\n",
        // -Wunsequenced: a modification and a use the log finds unsequenced, compiled again for it; and an expression
        // compiled again that declares a type, which its first compile declared already.
        "int f(int i, int* a) { a[i] = i++; return i; }\n",
        "int f(int x) { return x++ + x; }\n",
        "int f(int x) { if ((x = 1) && x == (int)sizeof(struct S { int a; })) { return 1; } return 0; }\n",
        // A pragma the full pipeline acts on or reports: in the main file, once and GCC system_header are its warnings.
        "#pragma once\nint f(void) { return 0; }\n",
        "#pragma GCC system_header\nint f(void) { return 0; }\n",
        "#pragma unroll\nint f(void) { return 0; }\n",
        // __VA_OPT__ in a macro that isn't variadic: the full pipeline's warning, object-like or function-like.
        "#define X __VA_OPT__(1)\nint f(void) { return 0; }\n",
        "#define F(a) __VA_OPT__(a)\nint f(void) { return 0; }\n",
        // -Wdangling-else: an else an inner if takes, in an outer if without one (directly, or through a loop's body).
        "int f(int a, int b) { if (a) if (b) return 1; else return 2; return 0; }\n",
        "int f(int a, int b, int c) { if (a) if (b) if (c) return 1; else return 2; return 0; }\n",
        // -Wtautological-compare: one path on both sides (in parentheses too), two arrays, a pointer sum and its pointer;
        // and -Wstring-compare, through parentheses and casts; in a dead branch as well.
        "int f(int x) { return x == x; }\n",
        "int f(int x) { return (x) != x; }\n",
        "struct S { int a; struct S* next; };\nint f(struct S* p) { return p->next->a < p->next->a; }\n",
        "int g[4];\nint f(int i) { return g[i] >= g[i]; }\n",
        "int a[4], b[4];\nint f(void) { return a == b; }\n",
        "int f(int* p, unsigned n) { return p + n < p; }\n",
        "int f(const char* p) { return \"a\" == p; }\n",
        "int f(const char* p) { return p < ((const char*)\"z\"); }\n",
        "int f(int x) { if (0) { return x == x; } return 0; }\n",
        // -Wundefined-internal of a static function a dead branch alone calls (#3592's without code): a use all the same.
        "static int sf(void);\nint f(void) { return 0 ? sf() : 1; }\n",
        "static int sf(void);\nint f(void) { if (0) { (void)sf(); } return 1; }\n",
        // A floating constant an integer type can't hold, whose conversion is undefined, in the fold as in the program.
        "int f(void) { return (int)1e20; }\n",
        "unsigned f(void) { return (unsigned)-1.5; }\n",
        // -Wextern-initializer: an extern object's initializer at file scope, the first declarator's or a later one's.
        "extern int x = 1;\nint f(void) { return x; }\n",
        "extern int x, y = 2;\nint f(void) { return x + y; }\n",
        // An enumerator past INT64_MAX, written or implicit: the full pipeline's unsigned 64-bit enum (main's direct path
        // took 0xFFFFFFFFFFFFFFFFull for an int -1), or its -Wenum-too-large beside a negative value.
        "enum E { X = 0xFFFFFFFFFFFFFFFFull };\nint f(void) { return X > 0; }\n",
        "enum E { X = 0x8000000000000000ull, Y = -1 };\nint f(void) { return 0; }\n",
        "enum E { X = 0x7FFFFFFFFFFFFFFF, Y };\nint f(void) { return 0; }\n",
        // -Wswitch-bool: a _Bool, a comparison in parentheses, `^` of two _Bools, a conditional of comparisons, an
        // assignment's right operand, unary `+` of a _Bool, a dead switch's.
        "int f(_Bool b) { switch (b) { case 0: return 1; } return 0; }\n",
        "int f(int x) { switch ((x == 1)) { case 1: return 1; } return 0; }\n",
        "int f(_Bool a, _Bool b) { switch (a ^ b) { case 1: return 1; } return 0; }\n",
        "int f(int c, int x, int y) { switch (c ? x == 1 : y < 2) { case 1: return 1; } return 0; }\n",
        "int f(int x, int y) { switch (y = !x) { case 1: return 1; } return 0; }\n",
        "int f(_Bool b) { switch (+b) { case 1: return 1; } return 0; }\n",
        "int f(int x) { if (0) { switch (x < 1) { case 1: return 1; } } return 0; }\n",
        // -Wvoid-ptr-dereference: `*` of a pointer to void, a qualified one, in a dead branch; and a subscript of one, on
        // which the full pipeline stops.
        "void f(void* p) { (void)*p; }\n",
        "void f(const volatile void* p) { (void)*p; }\n",
        "void f(void* p) { if (0) { (void)*p; } }\n",
        "void f(void* p) { (void)p[0]; }\n",
        // -Wpointer-type-mismatch: a conditional of pointers to incompatible types, char's and unsigned char's, two
        // functions', in a constant conditional.
        "void* f(int c, int* p, long* q) { return c ? p : q; }\n",
        "void* f(int c, char* p, unsigned char* q) { return c ? p : q; }\n",
        "int g(int);\nlong h(long);\nvoid f(int c) { (void)(c ? g : h); }\n",
        "void* f(int* p, long* q) { return 1 ? p : q; }\n",
        // -Waddress-of-packed-member: the address of a packed record's int, of a member of its member, of a local's,
        // inside sizeof, of a member packed itself, of an int at an aligned packed record's odd offset.
        "struct __attribute__((packed)) P { char c; int i; };\nint* f(struct P* p) { return &p->i; }\n",
        "struct In { int x; };\nstruct __attribute__((packed)) P { char c; struct In sub; };\nint* f(struct P* p) { return &p->sub.x; }\n",
        "struct __attribute__((packed)) P { char c; int i; };\nint f(void) { struct P s = { 0, 1 }; int* q = &s.i; return *q; }\n",
        "struct __attribute__((packed)) P { char c; int i; };\nunsigned long f(struct P* p) { return sizeof(&p->i); }\n",
        "struct Q { char c; int i __attribute__((packed)); };\nint* f(struct Q* q) { return &q->i; }\n",
        "struct __attribute__((packed, aligned(4))) Q { char c; int j; };\nint* f(struct Q* q) { return &q->j; }\n",
        // -Warray-bounds: a constant index past a named array's end (its end too, but under `&`), before its start, past
        // a row's or a string literal's, in parentheses.
        "int a[3];\nint f(void) { return a[3]; }\n",
        "int a[3];\nint* f(void) { return &a[4]; }\n",
        "int f(void) { int a[3] = { 0 }; return a[-1]; }\n",
        "int b[2][3];\nint f(void) { return b[1][5]; }\n",
        "int b[2][3];\nint* f(void) { return b[2]; }\n",
        "int f(void) { return \"abc\"[5]; }\n",
        "int a[3];\nint f(void) { return (a)[5]; }\n",
        // -Wreturn-stack-address: a local's, a parameter's and a member's address, through a cast, arithmetic, sizeof and
        // a conditional's arm (a dead one too), an element at a variable index, a local array, a row, a compound literal.
        "int* f(void) { int x = 0; return &x; }\n",
        "long f(int y) { return -(long)&y & 4095; }\n",
        "struct S { int a; };\nint* f(struct S s) { return &s.a; }\n",
        "unsigned long f(void) { int x = 0; return sizeof(&x) + (unsigned long)x; }\n",
        "int* f(void) { int x = 0; return 0 ? &x : 0; }\n",
        "int* f(int i) { int a[4] = { 0 }; return &a[i]; }\n",
        "char* f(void) { char s[] = \"abc\"; return s; }\n",
        "int* f(int i) { int a[2][3] = { { 0 } }; return a[i]; }\n",
        "int* f(void) { return (int[2]){ 1, 2 }; }\n",
        // -Wsizeof-pointer-memaccess: memcpy's size the pointer its destination or source is, memset's, a member's, in a
        // dead branch; -Wabsolute-value: abs of a long, an unsigned, a _Bool, a double, fabs of an int.
        "void* memcpy(void*, const void*, unsigned long);\nvoid f(int* p, int* q) { memcpy(p, q, sizeof(p)); }\n",
        "void* memcpy(void*, const void*, unsigned long);\nvoid f(int* p, int* q) { memcpy(p, q, (sizeof q)); }\n",
        "void* memset(void*, int, unsigned long);\nvoid f(int* p) { memset(p, 0, sizeof(p)); }\n",
        "struct S { char* buf; };\nvoid* memcpy(void*, const void*, unsigned long);\nvoid f(struct S* s, const char* c) { memcpy(s->buf, c, sizeof(s->buf)); }\n",
        "void* memcpy(void*, const void*, unsigned long);\nvoid f(int* p, int* q) { if (0) { memcpy(p, q, sizeof(p)); } }\n",
        "int abs(int);\nlong f(long x) { return abs(x); }\n",
        "int abs(int);\nint f(unsigned x) { return abs(x); }\n",
        "int abs(int);\nint f(_Bool b) { return abs(b); }\n",
        "int abs(int);\nint f(double d) { return abs(d); }\n",
        "double fabs(double);\ndouble f(int x) { return fabs(x); }\n",
        // -Wempty-body: an if's empty statement on its condition's line, and a switch's.
        "int f(int x) { if (x); return x; }\n",
        "int f(int x) { switch (x); return x; }\n",
        // ... and a for's or a while's (#3667), on its `)`'s line, of a loop that is a block's own statement with a
        // statement after it that is a compound one or starts past the keyword's column, in bytes: on one line, in a short
        // text that fast_lex_one lexes as in a window's; indented deeper (a tab is a column, one column is enough); after
        // a block; a block, a declaration, a label, an empty statement, a case; a header over two lines; a `)` a macro
        // gives, an empty macro before the `;`; a dead branch's; past an #else; a conditional whose group the text doesn't
        // say; a statement an empty macro starts, or an empty function-like one's `;`.
        "int f(int x) { while (x--); return x; }\n",
        "int f(int x) { for (; x; x--); return x; }\n",
        "int f(int x) { while (x--); return x; }\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    for (int i = 0; i < x; i++);\n        x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n\twhile (x--);\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    while (x--);\n     x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    while (x--);\n    {\n        x += 1;\n    }\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x, int y)\n{\n    if (y) { y = 2; }\n    while (x--);\n        x += y;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    while (x--);\n        int y = x;\n    return y;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    while (x--);\n      L: x += 1;\n    if (x < 3) goto L;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    while (x--);\n        ;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    switch (x) {\n    case 0: x = 3;\n    while (x--);\n      case 1: x += 1;\n    }\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x, int y)\n{\n    while (x-- &&\n           y);\n        x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "#define LOOP(v) while ((v)--)\nint f(int x)\n{\n    LOOP(x);\n        x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "#define EMPTY\nint f(int x)\n{\n    while (x--) EMPTY;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    if (0) {\n        while (x--);\n            x += 1;\n    }\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n#ifndef NOPE\n    while (x--);\n#else\n    x = 2;\n#endif\n        return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    while (x--);\n#ifdef NOPE\n    x += 2;\n#else\n        x += 1;\n#endif\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "#define EMPTY\nint f(int x)\n{\n    while (x--);\n    EMPTY x += 1;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "#define testcase(X)\nint f(int x)\n{\n    while (x--);\n    testcase(x);\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        // ... and as the header's text reads 64 bytes a step (fast_cc_raw_header) or a token at a time: a character
        // constant's `;`, a string's `(`, a header past a step, a comment in it.
        "int f(const char* s)\n{\n    for (; *s && *s != ';'; s++);\n        return *s;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int g(const char*);\nint f(int x)\n{\n    while (x-- && g(\"a(b;c\"));\n        return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int a_quite_long_name_for_a_counter, int another_long_name_to_cross_a_step)\n{\n    for (; a_quite_long_name_for_a_counter < "
        "another_long_name_to_cross_a_step; a_quite_long_name_for_a_counter++);\n        return a_quite_long_name_for_a_counter;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        "int f(int x)\n{\n    while (x-- /* ) ; */ > 0);\n        return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        // ... and where macros give a for's `;`s and `)` (the text's `)` is another's, a later `(`'s macro its match), the
        // loop's `;` on the line its `)` is expanded on, the next statement after it there, and the line after the text's
        // `;` starting as it does (fast_cc_raw_macros_balanced).
        "#define SEP ;\n#define RP )\n#define LP (\nint f(int x)\n{\n    int i;\n    for (i = 0 SEP i < x SEP i++ RP ; x++ ; LP x++ ) ;\n"
        "    x++;\n    return x;\n}\n" BUSTER_DIRECT_TEST_TAIL,
        // -Wsizeof-array-decay: sizeof of an array under + and a comma.
        "int f(void) { int a[3] = { 0 }; return (int)sizeof(a + 0); }\n",
        "int f(void) { int a[3] = { 0 }; return (int)sizeof((0, a)); }\n",
        // -Wpointer-to-int-cast and its family: a pointer to an int, a char and an enum, an int and a char to a pointer,
        // in sizeof too.
        "int f(void* p) { return (int)p; }\n",
        "char f(char* p) { return (char)p; }\n",
        "enum E { A };\nenum E f(void* p) { return (enum E)p; }\n",
        "int* f(int x) { return (int*)x; }\n",
        "void* f(char c) { return (void*)c; }\n",
        "unsigned long f(void* p) { return sizeof((int)p); }\n",
        // -Wgnu-designator: an array designator without its `=`.
        "int a[3] = { [1] 2 };\nint f(void) { return a[1]; }\n",
        "int f(void) { int a[3] = { [1] 2 }; return a[1]; }\n",
        // format_arg naming a parameter that isn't a string, past the parameters, on a function that doesn't return a
        // string or has no prototype; returns_twice on an object; may_alias with an argument (errors and
        // -Wignored-attributes).
        "char* f(int x) __attribute__((format_arg(1)));\n",
        "char* f(const char* s) __attribute__((format_arg(2)));\n",
        "int f(const char* s) __attribute__((format_arg(1)));\n",
        "char* f() __attribute__((format_arg(1)));\n",
        "int v __attribute__((returns_twice));\n",
        "int x __attribute__((may_alias(1)));\n",
        // -Wfortify-source: memcpy past a local array, a global's sum with a constant, a member array past its record, a
        // scalar's address, a sum spilled for the call; strcpy of a literal, strncpy's size, bcopy's destination, an
        // unused inline body's.
        "void* memcpy(void*, const void*, unsigned long);\nvoid f(const char* s) { char b[4]; memcpy(b, s, 8); (void)b; }\n",
        "void* memset(void*, int, unsigned long);\nchar g[8];\nvoid f(void) { memset(g + 6, 0, 3); }\n",
        "void* memcpy(void*, const void*, unsigned long);\nstruct P { int x; char buf[4]; };\n"
        "void f(const char* s) { struct P p; memcpy(p.buf, s, 5); (void)p; }\n",
        "void* memcpy(void*, const void*, unsigned long);\nvoid f(const char* s) { int x; memcpy(&x, s, 8); (void)x; }\n",
        "void* memcpy(void*, const void*, unsigned long);\nvoid f(const char* s) { char b[4]; memcpy(b + 1 + 1, s, 3); (void)b; }\n",
        "char* strcpy(char*, const char*);\nvoid f(void) { char b[4]; strcpy(b, \"hello\"); (void)b; }\n",
        "char* strncpy(char*, const char*, unsigned long);\nvoid f(const char* s) { char b[4]; strncpy(b, s, 8); (void)b; }\n",
        "void bcopy(const void*, void*, unsigned long);\nvoid f(const char* s) { char b[4]; bcopy(s, b, 8); (void)b; }\n",
        "void* memcpy(void*, const void*, unsigned long);\nstatic inline void f(const char* s) { char b[4]; memcpy(b, s, 8); (void)b; }\n"
        "int main(void) { return 0; }\n",
        // A bit-field wider than its type, an int's or a _Bool's; a string longer than its array, at file scope, in a
        // block and as a member's; an inline main (errors and -Wexcess-initializers).
        "struct S { int a : 33; };\nint f(struct S* s) { return s->a; }\n",
        "struct S { _Bool b : 2; };\nint f(struct S* s) { return s->b; }\n",
        "char s[2] = \"abc\";\n",
        "int f(void) { char s[2] = \"abc\"; return s[0]; }\n",
        "struct T { char s[2]; int n; };\nstruct T t = { \"abc\", 1 };\n",
        "inline int main(void) { return 0; }\n",
        // -Wparentheses-equality: an if's and a while's condition a parenthesized comparison for equality, a member's
        // and a dereference's.
        "int f(int x) { if ((x == 1)) { return 1; } return 0; }\n",
        "int f(int x) { while ((x == 1)) { x += 1; } return x; }\n",
        "struct S { int a; };\nint f(struct S* s, int* p) { if ((s->a == 1)) { return 1; } return *p; }\n",
        "int f(int* p) { do { p += 1; } while (((*p == 1))); return 0; }\n",
        // A punctuator after an empty macro's name (an object's, a function's): the window wrote no punctuator's data,
        // so it kept the name's id, a macro's `(` to -Wparentheses-equality and a difference between two paths to the
        // self-comparisons'. A window lexes these: a comment of more than 80 bytes follows them.
        "#define EMPTY\nint f(int x, int y) { if (EMPTY (x == y)) { return 1; } return 0; }\n" BUSTER_DIRECT_TEST_TAIL,
        "#define E(v)\nint f(int x, int y) { while (E(1) (x == y)) { x += 1; } return x; }\n" BUSTER_DIRECT_TEST_TAIL,
        "#define EMPTY\nstruct S { int a; };\nint f(struct S s) { return s EMPTY .a == s.a; }\n" BUSTER_DIRECT_TEST_TAIL,
        "#define EMPTY\nint f(int* p) { return p EMPTY [0] == p[0]; }\n" BUSTER_DIRECT_TEST_TAIL,
        // -Wsizeof-pointer-memaccess compares the destination and sizeof's operand without their parentheses: one a
        // macro's (data 1), or inside the operand only.
        "void *memset(void *, int, unsigned long);\nstruct S { char *buf; };\n#define FIELD(p) ((p)->buf)\n"
        "void f(struct S *s) { memset((s)->buf, 0, sizeof(FIELD(s))); }\n" BUSTER_DIRECT_TEST_TAIL,
        "void *memset(void *, int, unsigned long);\nstruct S { char *buf; };\n#define ALWAYS(X) (X)\n"
        "void f(struct S *s) { memset(ALWAYS(s)->buf, 0, sizeof((s)->buf)); }\n" BUSTER_DIRECT_TEST_TAIL,
        "void *memset(void *, int, unsigned long);\nstruct S { char *buf; };\n"
        "void f(struct S *s) { memset(s->buf, 0, sizeof((s)->buf)); }\n" BUSTER_DIRECT_TEST_TAIL,
        // -Wformat and its family: printf's int conversion of a long, a string of an int (in a dead branch and in
        // sizeof too, as the full pipeline checks every call's), one conversion short and one over, an invalid
        // specifier, a non-literal format without arguments (-Wformat-security); fprintf's and snprintf's formats,
        // `%ld` of a long long, `%c` of a _Bool, a `*` width of a long.
        "int printf(const char*, ...);\nint f(long l) { return printf(\"%d\\n\", l); }\n",
        "int printf(const char*, ...);\nint f(void) { if (0) { return printf(\"%s\", 1); } return 0; }\n",
        "int printf(const char*, ...);\nunsigned long f(void) { return sizeof(printf(\"%s\", 1)); }\n",
        "int printf(const char*, ...);\nint f(int i) { return printf(\"%d %d\\n\", i); }\n",
        "int printf(const char*, ...);\nint f(int i) { return printf(\"x\\n\", i); }\n",
        "int printf(const char*, ...);\nint f(int i) { return printf(\"%y\\n\", i); }\n",
        "int printf(const char*, ...);\nint f(const char* s) { return printf(s); }\n",
        "int fprintf(void*, const char*, ...);\nint f(void* o, char* s) { return fprintf(o, \"%d\\n\", s); }\n",
        "int snprintf(char*, unsigned long, const char*, ...);\nint f(char* b, long long ll) { return snprintf(b, 8, \"%ld\", ll); }\n",
        "int printf(const char*, ...);\nint f(_Bool b) { return printf(\"%c\", b); }\n",
        "int printf(const char*, ...);\nint f(long w, int i) { return printf(\"%*d\", w, i); }\n",
        // A `long *` and a `long long *` (-Wincompatible-pointer-types, an error): an initializer, an assignment, an
        // argument, a return, a pointer to one, an unsigned one's, a file-scope address and an array's decay.
        "void f(long* p) { long long* q = p; (void)q; }\n",
        "void f(long long* p) { long* q; q = p; (void)q; }\n",
        "void g(long long*);\nvoid f(long* p) { g(p); }\n",
        "long* f(long long* p) { return p; }\n",
        "void f(long** p) { long long** q = p; (void)q; }\n",
        "void f(unsigned long* p) { unsigned long long* q = p; (void)q; }\n",
        "long long x;\nlong* p = &x;\n",
        "long long a[2];\nlong* p = a;\n",
        // A long double in a checked inline body is taken only as a copy, a void cast, a comparison of two and a long
        // double parameter's argument: its arithmetic, a conversion to double, a comparison with an int and a call with a
        // double parameter leave, and so do a _Complex double's body, an emitted body (a call of fp_barrierl) and a
        // function with external linkage.
        "static inline long double f(long double x) { return x + x; }\nint g(void) { return 0; }\n",
        "static inline double f(long double x) { return x; }\nint g(void) { return 0; }\n",
        "static inline int f(long double x) { return x < 1; }\nint g(void) { return 0; }\n",
        "void h(double);\nstatic inline void f(long double x) { h(x); }\nint g(void) { return 0; }\n",
        "static inline void f(_Complex double x) { volatile _Complex double y; y = x; }\nint g(void) { return 0; }\n",
        "static inline long double fp_barrierl(long double x) { volatile long double y = x; return y; }\n"
        "double g(double d) { return (double)fp_barrierl(d); }\n",
        "static inline void fp_force_evall(long double x) { volatile long double y; y = x; }\nvoid g(double d) { fp_force_evall(d); }\n",
        "long double fp(long double x) { volatile long double y = x; return y; }\n",
        // A mode this path doesn't model (TI, TF) on a declarator, a used typedef's, a member's; a declarator's mode on a
        // pointer; register_t's pointer as a long long's.
        "typedef int ti __attribute__((mode(TI)));\nint f(void) { return sizeof(ti); }\n",
        "struct S { int a __attribute__((mode(TI))); };\nint f(void) { return sizeof(struct S); }\n",
        "long long x __attribute__((mode(TI)));\n",
        "typedef float __attribute__((mode(TF))) tf;\nint f(void) { return sizeof(tf); }\n",
        "struct S { int __attribute__((mode(TI))) a; int b; };\nint f(void) { return sizeof(struct S); }\n",
        "int* p __attribute__((mode(DI)));\n",
        "typedef int register_t __attribute__ ((__mode__ (__word__)));\nregister_t r;\nlong long* q = &r;\n",
        // Unused, and still the full pipeline's error: a floating mode on an int, a mode on a pointer's declarator, an
        // unknown mode.
        "typedef int sf __attribute__((mode(SF)));\nint f(void) { return 0; }\n",
        "typedef int* ip __attribute__((mode(DI)));\nint f(void) { return 0; }\n",
        "typedef int oi __attribute__((mode(OI)));\nint f(void) { return 0; }\n",
        // An array of unknown size whose initializer has a designator or elides an aggregate element's braces (main's
        // direct path counted its commas): locals and compound literals.
        "int f(void) { int a[] = { [5] = 1 }; return sizeof(a); }\n",
        "int f(void) { int a[] = { 1, 2, [7] = 3 }; return sizeof(a); }\n",
        "struct P { int x, y; };\nint f(void) { struct P a[] = { 1, 2, 3, 4 }; return sizeof(a); }\n",
        "int f(void) { int a[][2] = { 1, 2, 3, 4, 5 }; return sizeof(a); }\n",
        "int f(void) { return sizeof((int[]){ [3] = 1 }); }\n",
        // An attribute after a bit-field's width (main's direct path took it for another member's start).
        "struct S { int a : 3 __attribute__((packed)); int b; };\nint f(void) { return sizeof(struct S); }\n",
        "struct S { unsigned a : 3 __attribute__((mode(DI))); int b; };\nint f(void) { return sizeof(struct S); }\n",
        "struct S { int a : 3, b : 4 __attribute__((aligned(8))); };\nint f(void) { return sizeof(struct S); }\n",
        // An __int128 bit-field (#3587), whose 16-byte unit main's direct path read at the wrong place and through 4 bytes:
        // a member past its unit's first 64 bits, and a signed one read whole.
        "struct B { unsigned __int128 a : 20; __int128 b : 40; int k; unsigned __int128 c : 3; };\n"
        "int f(struct B* s) { if (s->c) { return 1; } return 0; }\n",
        "struct B { unsigned __int128 a : 20; __int128 b : 40; };\n__int128 f(struct B* s) { return s->b; }\n",
        // `#define NAME digits` lines, which a fast path reads (#3596): a redefinition with other text, by such a line and
        // by another form, either way round; the predefines' __STDC__ (one such line) undefined and defined again; a
        // builtin's name.
        "#define X 1\n#define X 2\nint f(void) { return X; }\n",
        "#define X 1\n#define X (1)\nint f(void) { return X; }\n",
        "#define X (1)\n#define X 1\nint f(void) { return X; }\n",
        "#undef __STDC__\nint f(void) { return 0; }\n",
        "#define __STDC__ 1\nint f(void) { return 0; }\n",
        "#define __LINE__ 1\nint f(void) { return 0; }\n",
        "#define defined 1\nint f(void) { return 0; }\n",
    };
    // With the warnings' checks on (without -w): -w only takes a check's refusal away, so each case leaves either way.
    for (uint32_t i = 0; i < sizeof(bail_cases) / sizeof(bail_cases[0]); i += 1)
    {
        if (c_direct_test_compile_mode(bail_cases[i], obj_path, 1, NULL, NULL, (CDirectTestMode){ .warnings = true }))
        {
            passed += 1u;
        }
        else
        {
            fprintf(stderr, "test-direct: FAIL bailout case %u\n", i);
            failed += 1u;
        }
    }

    // The block after a designator extends an incomplete array; the general evaluator handles the expression after it
    // and the final designator. (#3577: a second block over the first, `[0] = 300, 101, ...`, is the full pipeline's
    // -Winitializer-overrides, and 12345678 for 24910 its -Wconstant-conversion: bailout cases above.)
    static const char table_source[] =
        "const unsigned short table[] = { [2] = 77, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,"
        " 9+7, [22] = 24910 };";
    static const uint16_t expected_table[] = {
        0, 0, 77, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 0, 0, 24910
    };
    if (c_direct_test_compile_source_with(table_source, obj_path, 0, NULL, 0, false, NULL, NULL, NULL, NULL, expected_table, sizeof(expected_table), (CDirectTestMode){ 0 }))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL integer initializer bytes\n");
        failed += 1u;
    }

    // Widen mixed-case hex literals at every width, including unsigned 32-bit values.
    // A suffixed literal, a wide literal and expressions make the window resume scalar decoding.
    static const char hex_source[] =
        "#define A 71\n#define B 0\n#define OCTAL 010\n#undef A\n#define A 91\n"
        "const unsigned long long hex[] = { 0x0,0XA,0xff,0xAbC,0xF00D,0x12345,0xaBcDeF,0x7654321,"
        "0x7fffffff,0X80000000,0xFFFFFFFF,0x00000000,0xB0,0XfF,0x1,0xC,"
        "0xF0u,0x100000000,0x10+1,A,B,OCTAL,__LINE__,"
        "0x1,0x2,0x3,0x4,0x5,0x6,0x7,0x8,0x9,};\n"
        "/* Padding keeps the last hex group inside the SIMD window while the parser crosses the macro expansions. */\n";
    static const uint64_t expected_hex[] = {
        0, 10, 255, 2748, 61453, 74565, 11259375, 124076833,
        2147483647, 2147483648, 4294967295, 0, 176, 255, 1, 12,
        240, UINT64_C(4294967296), 17, 91, 0, 8, 6, 1, 2, 3, 4, 5, 6, 7, 8, 9,
    };
    if (c_direct_test_compile_source_with(hex_source, obj_path, 0, NULL, 0, false, NULL, NULL, NULL, NULL, expected_hex, sizeof(expected_hex), (CDirectTestMode){ 0 }))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL hexadecimal initializers and decimal macro definitions\n");
        failed += 1u;
    }

    // #3577: a `#define NAME digits` line keeps the text a redefinition compares: the same definition again, by such a
    // line and by the directive reader (two blanks), and a name defined again after its #undef.
    static const char same_source[] = "#define X 1\n#define X 1\n#define X  1\n#define Y 2\n#undef Y\n#define Y 3\nconst int v[] = { X, Y };\n";
    static const int32_t expected_same[] = { 1, 3 };
    if (c_direct_test_compile_source_with(same_source, obj_path, 0, NULL, 0, false, NULL, NULL, NULL, NULL, expected_same, sizeof(expected_same), (CDirectTestMode){ 0 }))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL a decimal macro defined again\n");
        failed += 1u;
    }

    // #3577: with a predefines file (--predefines), which doesn't define it, __FLT_EVAL_METHOD__ is still the full
    // pipeline's builtin: defined, of the request's value, and neither undefined nor defined again quietly.
    char predefs_path[128];
    snprintf(predefs_path, sizeof(predefs_path), "/tmp/buster_direct_predefs_%d.h", (int)getpid());
    FILE* predefs_file = fopen(predefs_path, "wb");
    bool predefs_ok = predefs_file != NULL;
    if (predefs_ok)
    {
        static const char predefs[] = "#define __x86_64__ 1\n#define __LP64__ 1\n#define __STDC__ 1\n#define __STDC_VERSION__ 201710L\n";
        predefs_ok = fwrite(predefs, 1, sizeof(predefs) - 1u, predefs_file) == sizeof(predefs) - 1u;
        predefs_ok = fclose(predefs_file) == 0 && predefs_ok;
    }
    const CDirectTestMode file_mode = { .predefines_path = predefs_path };
    static const int32_t expected_eval[] = { 1, 0 };
    predefs_ok = predefs_ok &&
                 c_direct_test_compile_source_with("#ifdef __FLT_EVAL_METHOD__\nconst int v[] = { 1, __FLT_EVAL_METHOD__ };\n#else\n"
                                                   "const int v[] = { 2, 2 };\n#endif\n" BUSTER_DIRECT_TEST_TAIL,
                                                   obj_path, 0, NULL, 0, false, NULL, NULL, NULL, NULL, expected_eval, sizeof(expected_eval), file_mode);
    predefs_ok = predefs_ok && c_direct_test_compile_mode("#undef __FLT_EVAL_METHOD__\nint f(void) { return 0; }\n" BUSTER_DIRECT_TEST_TAIL,
                                                          obj_path, 1, NULL, NULL, file_mode);
    predefs_ok = predefs_ok && c_direct_test_compile_mode("#define __FLT_EVAL_METHOD__ 0\nint f(void) { return 0; }\n" BUSTER_DIRECT_TEST_TAIL,
                                                          obj_path, 1, NULL, NULL, file_mode);
    unlink(predefs_path);
    if (predefs_ok)
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL __FLT_EVAL_METHOD__ with a predefines file\n");
        failed += 1u;
    }

    // #3592: `#define NAME BODY` lines whose body is one token, defined from the line's bytes without the directive
    // reader (fast_pp_define_plain; where the line waits for its name, fast_pp_macro_plain at the first use): a decimal,
    // an octal, a hexadecimal, a suffixed and a 33-bit number, an identifier, a keyword and a plain string, each defined
    // again the same; and lines the reader takes, which must mean the same: an escaped string, a character constant.
    // Two blanks, a comment or a blank after the token are the bytes' too.
    static const char one_token_source[] =
        "#define A 7\n#define B 010\n#define C 0x1F\n#define D 4294967296\n#define E 5u\n#define F A\n#define G int\n"
        "#define H 123456789\n#define S \"abc\"\n#define F A\n#define G int\n#define S \"abc\"\n#define C 0x1F\n"
        "#define I  8\n#define J 9 /* nine */\n#define K 10 \n#define T \"a\\tb\"\n#define U 'x'\n"
        "const G v[] = { A, B, C, (G)(D >> 32), (G)E, F, H, I, J, K, sizeof(S), sizeof(T), U };\n" BUSTER_DIRECT_TEST_TAIL;
    static const int32_t expected_one_token[] = { 7, 8, 31, 1, 5, 7, 123456789, 8, 9, 10, 4, 4, 'x' };
    if (c_direct_test_compile_source_with(one_token_source, obj_path, 0, NULL, 0, false, NULL, NULL, NULL, NULL, expected_one_token,
                                          sizeof(expected_one_token), (CDirectTestMode){ 0 }) &&
        c_direct_test_compile_mode("#define F A\n#define F B\nint f(void) { return 0; }\n" BUSTER_DIRECT_TEST_TAIL, obj_path, 1, NULL, NULL,
                                   (CDirectTestMode){ 0 }) &&
        c_direct_test_compile_mode("#define S \"abc\"\n#define S \"abd\"\nint f(void) { return 0; }\n" BUSTER_DIRECT_TEST_TAIL, obj_path, 1,
                                   NULL, NULL, (CDirectTestMode){ 0 }))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL one-token macro definitions\n");
        failed += 1u;
    }

    // #3592: a predefined macro's floating literal is read where it is first used, and only there: the values of a
    // double, a float and the smallest denormal, and a literal the full pipeline diagnoses (a _Float16's F16 suffix)
    // left unused, then used.
    char float_path[128];
    snprintf(float_path, sizeof(float_path), "/tmp/buster_direct_float_predefs_%d.h", (int)getpid());
    FILE* float_file = fopen(float_path, "wb");
    bool floats_ok = float_file != NULL;
    if (floats_ok)
    {
        static const char float_predefs[] =
            "#define __x86_64__ 1\n#define __LP64__ 1\n#define __STDC__ 1\n#define __STDC_VERSION__ 201710L\n"
            "#define __DBL_DENORM_MIN__ 4.9406564584124654e-324\n#define __DBL_MAX__ 1.7976931348623157e+308\n"
            "#define __FLT16_MAX__ 6.5504e+4F16\n#define __FLT_EPSILON__ 1.19209290e-7F\n#define __FLT_MAX__ 3.40282347e+38F\n";
        floats_ok = fwrite(float_predefs, 1, sizeof(float_predefs) - 1u, float_file) == sizeof(float_predefs) - 1u;
        floats_ok = fclose(float_file) == 0 && floats_ok;
    }
    const CDirectTestMode float_mode = { .predefines_path = float_path };
    const double expected_floats[] = { 1.7976931348623157e+308, 4.9406564584124654e-324, (double)3.40282347e+38F, (double)1.19209290e-7F };
    floats_ok = floats_ok &&
                c_direct_test_compile_source_with("const double v[] = { __DBL_MAX__, __DBL_DENORM_MIN__, __FLT_MAX__, __FLT_EPSILON__ };\n"
                                                  BUSTER_DIRECT_TEST_TAIL, obj_path, 0, NULL, 0, false, NULL, NULL, NULL, NULL, expected_floats,
                                                  sizeof(expected_floats), float_mode);
    floats_ok = floats_ok && c_direct_test_compile_mode("const double v = __FLT16_MAX__;\n" BUSTER_DIRECT_TEST_TAIL, obj_path, 1, NULL, NULL, float_mode);
    unlink(float_path);
    if (floats_ok)
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL a predefined macro's floating literal\n");
        failed += 1u;
    }

    if (c_direct_test_tables_and_inline_bodies(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL initialized data or deferred function order\n");
        failed += 1u;
    }

    if (c_direct_test_declarations(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL declarations' symbols: inline definitions, labels, visibility, weak\n");
        failed += 1u;
    }

    if (c_direct_test_emit())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL the emitter's instruction forms\n");
        failed += 1u;
    }

    if (c_direct_test_join_sinks(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL the join's places for three sinks' fragments\n");
        failed += 1u;
    }

    if (c_direct_test_join_long())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL the join of a long fragment\n");
        failed += 1u;
    }

    if (c_direct_test_join(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL the join of a sink of its own, or the static locals' numbers\n");
        failed += 1u;
    }

    if (c_direct_test_lists(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL a list's separators and closers\n");
        failed += 1u;
    }

    if (c_direct_test_lexer())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL lexer\n");
        failed += 1u;
    }

    // The front's two passes (#3703): pass A's frozen readings, and the tokens where it meets the windows.
    if (c_direct_test_scan())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL the scan's readings\n");
        failed += 1u;
    }

    if (c_direct_test_passes())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL the two passes' tokens\n");
        failed += 1u;
    }

    if (c_direct_test_directive_lines())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL directive lines read where they stand\n");
        failed += 1u;
    }

    if (c_direct_test_waiting())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL definitions that wait for their names\n");
        failed += 1u;
    }

    if (c_direct_test_macros())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL macro calls and directives\n");
        failed += 1u;
    }

    if (c_direct_test_macro_arguments(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL macro argument lines and arity\n");
        failed += 1u;
    }

    if (c_direct_test_small_unit())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL a small unit's start\n");
        failed += 1u;
    }

    if (c_direct_test_trigraph_scan())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL the trigraph scan\n");
        failed += 1u;
    }

    if (c_direct_test_language_tokens())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL the language modes' tokens\n");
        failed += 1u;
    }

    if (c_direct_test_language_compiles(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL the language modes' compiles\n");
        failed += 1u;
    }

    if (c_direct_test_admission())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL the driver's admission of the language modes and -w\n");
        failed += 1u;
    }

    if (c_direct_test_aliases(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL aliases and typeof\n");
        failed += 1u;
    }

    if (c_direct_test_specifiers(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL a declaration's specifiers\n");
        failed += 1u;
    }

    if (c_direct_test_strictness(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL direct parser strictness fixtures\n");
        failed += 1u;
    }

    if (c_direct_test_raw_strings(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL raw string literals and a directive's literals\n");
        failed += 1u;
    }

    if (c_direct_test_pointer_parameters(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL parenthesized pointer parameters\n");
        failed += 1u;
    }

    if (c_direct_test_asm(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL inline assembly\n");
        failed += 1u;
    }

    if (c_direct_test_atomics(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL musl's atomics' inline assembly\n");
        failed += 1u;
    }

    if (c_direct_test_huge_val(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL HUGE_VAL\n");
        failed += 1u;
    }

    if (c_direct_test_pretty_function(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL __PRETTY_FUNCTION__\n");
        failed += 1u;
    }

    if (c_direct_test_assert(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL glibc's assert\n");
        failed += 1u;
    }

    if (c_direct_test_tobody(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL glibc's tolower and toupper, and __builtin_constant_p's operand (#3592)\n");
        failed += 1u;
    }

    if (c_direct_test_empty_loop_bodies(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL a loop's empty body\n");
        failed += 1u;
    }

    if (c_direct_test_line_directives(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL #line's and a line marker's next line (#3608)\n");
        failed += 1u;
    }

    if (c_direct_test_noreturn(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL noreturn functions, function pointers against void * and __extension__ (#3592)\n");
        failed += 1u;
    }

    if (c_direct_test_round(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL ceil and floor\n");
        failed += 1u;
    }

    if (c_direct_test_user_labels(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL function-scope labels\n");
        failed += 1u;
    }

    if (c_direct_test_statement_depth(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL statement nesting\n");
        failed += 1u;
    }

    if (c_direct_test_unevaluated_registers(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL a sizeof operand's registers\n");
        failed += 1u;
    }

    if (c_direct_test_flags_arguments(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL a call's comparison argument\n");
        failed += 1u;
    }

    if (c_direct_test_dead_arms(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL dead arms of constant conditions\n");
        failed += 1u;
    }

    if (c_direct_test_skipped_ucns(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL skipped groups' UCNs, digit separators and dotted asm labels\n");
        failed += 1u;
    }

    if (c_direct_test_skipped_splices(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL skipped groups' line splices\n");
        failed += 1u;
    }

    if (c_direct_test_directive_arguments(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL directives among a macro call's arguments\n");
        failed += 1u;
    }

    if (c_direct_test_front_readings(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL the front's readings of splices, prefixes and long names (#3716)\n");
        failed += 1u;
    }

    if (c_direct_test_lone_returns(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL lone carriage returns\n");
        failed += 1u;
    }

    if (c_direct_test_ident_growth())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL identifier tables' growth\n");
        failed += 1u;
    }

    if (c_direct_test_overwrite(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL an object over a longer file\n");
        failed += 1u;
    }

    if (c_direct_test_include_search(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL include search past a directory without the header\n");
        failed += 1u;
    }

    if (c_direct_test_read_again(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL a header read again\n");
        failed += 1u;
    }

    if (c_direct_test_kept_files())
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL the files' mappings kept, released, and released by a bailout\n");
        failed += 1u;
    }

    if (c_direct_test_dependencies(obj_path))
    {
        passed += 1u;
    }
    else
    {
        fprintf(stderr, "test-direct: FAIL -MD's records of the files a unit reads\n");
        failed += 1u;
    }

    printf("test-direct: %u passed, %u failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}

int run_c_direct_tests(int argc, char** argv)
{
    int result = 0;
    if (argc >= 1 && strcmp(argv[0], "--differential") == 0)
    {
        result = c_direct_differential(argc - 1, argv + 1);
    }
    else
    {
        result = c_direct_unit_tests();
    }
    return result;
}
