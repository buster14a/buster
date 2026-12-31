// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Whether an output is made of the files that it is checked against, for test-foreign-corpus: a part of
// tests/linker/corpus_contents.c's checks.
//
// The contents check looks at the sections of the files that it is given. A linker that took another member of an archive, or another
// library, has code there that no file accounts for. mold's --trace also names members that it didn't load, and wild has none, so
// the output's own names have to say it:
//   - each name that it defines is one that a file defines, or a linker's own, or a library's data that it copies. That goes for local
//     names too, as mold makes those that an executable doesn't export local, and all make hidden ones so;
//   - each name that it leaves undefined is one that a file refers to.
// What a file brings without a name isn't seen.

#include <tests/linker/corpus_names.h>
#include <buster/base.h>
#include <buster/string.h>
#include <buster/arena.h>
#include <tests/linker/corpus.h>
#include <tests/linker/corpus_compare.h>
#include <tests/linker/corpus_contents.h>
#include <tests/linker/dynamic_image.h>
#include <tests/linker/resolve.h>
#include <elf.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct ForeignCorpusNamed ForeignCorpusNamed;
struct ForeignCorpusNamed
{
    ForeignCorpusHashes defined;
    ForeignCorpusHashes local;
    ForeignCorpusHashes referred;
    // Whether the files are those that may have been loaded alone. Of their definitions only merged constants count and the signatures of
    // groups, which mold's map doesn't have.
    bool opened;
    // For its wrapped names alone.
    const ForeignCorpusOutput* line;
    Arena* arena;
};

// A name's hash without its version.
static uint64_t foreign_corpus_bare_hash(const char* name)
{
    char bare[4096];
    const size_t length = strcspn(name, "@");
    const bool versioned = name[length] != 0 && length != 0 && length < sizeof(bare);
    if (versioned)
    {
        memcpy(bare, name, length);
        bare[length] = 0;
    }
    return foreign_corpus_name_hash(versioned ? bare : name);
}

// Whether a symbol is of a mergeable section or a group's own.
static bool foreign_corpus_unmapped(const ForeignCorpusObject* object, uint64_t symbol)
{
    const ForeignCorpusSection* section = &object->sections[foreign_corpus_object_section(object, symbol)];
    return (section->sh_flags & SHF_MERGE) != 0 || section->sh_type == SHT_GROUP;
}

static void foreign_corpus_named_file(void* context, String8 file, const char* path)
{
    (void)path;
    ForeignCorpusNamed* named = context;
    Elf64_Ehdr header = { 0 };
    memcpy(&header, file.pointer, file.length >= sizeof(header) ? sizeof(header) : 0);
    const ForeignCorpusObject object = header.e_type == ET_REL ? foreign_corpus_object(file) : (ForeignCorpusObject){ 0 };
    for (uint64_t i = 1; i < object.first_global && i < object.symbol_count; i += 1)
    {
        if (!named->opened || foreign_corpus_unmapped(&object, i))
        {
            foreign_corpus_hashes_add(&named->local, foreign_corpus_bare_hash(foreign_corpus_object_name(&object, i)));
        }
    }
    for (uint64_t i = object.first_global; i < object.symbol_count; i += 1)
    {
        const char* own = foreign_corpus_object_name(&object, i);
        const bool undefined = object.symbols[i].st_shndx == SHN_UNDEF;
        const uint64_t mark = named->arena->length;
        // A definition may be referred to by its file as well, by the name that wraps it.
        const char* reference = foreign_corpus_reference(named->line, own, named->arena);
        if (!undefined && (!named->opened || foreign_corpus_unmapped(&object, i)))
        {
            foreign_corpus_hashes_add(&named->defined, foreign_corpus_bare_hash(own));
        }
        if (undefined || reference != own)
        {
            foreign_corpus_hashes_add(&named->referred, foreign_corpus_bare_hash(reference));
        }
        arena_pop_to(named->arena, mark);
    }
}

// Whether the loader copies a library's data to an address, whose names there are the library's.
static bool foreign_corpus_copied_to(const ForeignCorpusOutput* output, uint64_t address)
{
    const ForeignCorpusPlaced* placed = foreign_corpus_placed_at(output, address);
    return placed != 0 && placed->type == R_X86_64_COPY;
}

// Whether a name is one that a linker makes beside those of foreign_corpus_synthesized: __dso_handle where no start-up object has it,
// and two of wild's.
static bool foreign_corpus_made_name(const char* name)
{
    return strcmp(name, "__dso_handle") == 0 || strcmp(name, "__end") == 0 || strcmp(name, "__tdata_start") == 0;
}

// How many names of an output are none of the files', the first few printed unless `quiet`.
static uint64_t foreign_corpus_foreign_names(const DynamicTestImage* image, const ForeignCorpusLoaded* loaded, bool quiet, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignCorpusOutput output = foreign_corpus_output(image, arena);
    output.wraps = loaded->wraps;
    output.wrap_count = loaded->wrap_count;
    ForeignCorpusNamed named = { .line = &output, .arena = arena };
    const ForeignCorpusVersions versions = foreign_corpus_versions(image, arena);
    uint64_t result = output.ready ? 0 : 1;
    if (output.ready)
    {
        foreign_corpus_each_file(loaded, foreign_corpus_named_file, &named);
        const ForeignCorpusLoaded opened = { .files = loaded->opened, .count = loaded->opened_count };
        named.opened = true;
        foreign_corpus_each_file(&opened, foreign_corpus_named_file, &named);
        foreign_corpus_hashes_sort(&named.defined);
        foreign_corpus_hashes_sort(&named.local);
        foreign_corpus_hashes_sort(&named.referred);
    }
    static const char* const tables[] = { ".symtab", ".dynsym" };
    for (uint32_t t = 0; output.ready && t < BUSTER_ARRAY_LENGTH(tables); t += 1)
    {
        const ForeignCorpusTable table = foreign_corpus_table(image, tables[t]);
        for (uint64_t i = 1; i < table.count; i += 1)
        {
            const Elf64_Sym* symbol = &table.symbols[i];
            const char* name = foreign_corpus_symbol_name(image, &table, i);
            const uint8_t type = ELF64_ST_TYPE(symbol->st_info);
            const bool local = ELF64_ST_BIND(symbol->st_info) == STB_LOCAL;
            const bool defined = symbol->st_shndx != SHN_UNDEF;
            const ForeignCorpusHashes* from = defined ? &named.defined : &named.referred;
            const uint64_t hash = foreign_corpus_bare_hash(name);
            const bool known = name[0] == 0 || type == STT_FILE || type == STT_SECTION || foreign_corpus_is_among(from->values, from->count, hash) ||
                               (local && defined && foreign_corpus_is_among(named.local.values, named.local.count, hash));
            const bool made = !known && (foreign_corpus_synthesized(name) || foreign_corpus_made_name(name) || strncmp(name, "__start_", 8) == 0 || strncmp(name, "__stop_", 7) == 0 ||
                                         (defined && (foreign_corpus_copied_to(&output, symbol->st_value) || (symbol->st_shndx == SHN_ABS && foreign_corpus_defines_version(&versions, name)))));
            result += known || made ? 0 : 1;
            if (!known && !made && !quiet && result <= 8)
            {
                printf("    %s has %s, which none of the files %s\n", tables[t], name, defined ? "defines" : "refers to");
            }
        }
    }
    free(named.defined.values);
    free(named.local.values);
    free(named.referred.values);
    arena_pop_to(arena, mark);
    return result;
}

void foreign_corpus_expect_names(ForeignCorpus* corpus, const DynamicTestImage* image, const ForeignCorpusLoaded* loaded, const char* linker, const char* detail)
{
    const uint64_t foreign = foreign_corpus_foreign_names(image, loaded, false, corpus->arena);
    char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 128];
    snprintf(what, sizeof(what), "%s, by %s: %" PRIu64 " names", detail, linker, foreign);
    foreign_test_expect(&corpus->tally, foreign == 0, "the output's names are those of the files that it is made of", what);
}

// A definition and an import by other names: the first letter of one that a file has is left out. Both have to be seen.
void foreign_corpus_planted_names(ForeignCorpus* corpus, String8 file, const ForeignCorpusLoaded* loaded, const char* detail)
{
    static const char* const tables[] = { ".symtab", ".dynsym" };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(tables); c += 1)
    {
        const bool defined = c == 0;
        char* copy = malloc(file.length);
        if (copy != 0)
        {
            memcpy(copy, file.pointer, file.length);
        }
        const DynamicTestImage changed = foreign_corpus_image((String8){ .pointer = copy, .length = copy != 0 ? file.length : 0 });
        const ForeignCorpusTable table = foreign_corpus_table(&changed, tables[c]);
        bool renamed = false;
        for (uint64_t i = 1; !renamed && i < table.count; i += 1)
        {
            Elf64_Sym* symbol = (Elf64_Sym*)(uintptr_t)&table.symbols[i];
            renamed = ELF64_ST_BIND(symbol->st_info) == STB_GLOBAL && (symbol->st_shndx != SHN_UNDEF) == defined && strlen(foreign_corpus_symbol_name(&changed, &table, i)) > 6 &&
                      !foreign_corpus_synthesized(foreign_corpus_symbol_name(&changed, &table, i));
            symbol->st_name += renamed ? 1 : 0;
        }
        const uint64_t foreign = renamed ? foreign_corpus_foreign_names(&changed, loaded, true, corpus->arena) : 0;
        char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 128];
        snprintf(what, sizeof(what), "%s, renamed in %s: %" PRIu64 " names", detail, tables[c], foreign);
        foreign_test_expect(&corpus->tally, copy != 0 && changed.valid && (!renamed || foreign == 1),
                            defined ? "a definition that no file has is seen" : "an import that no file refers to is seen", what);
        corpus->names[c] += renamed ? 1 : 0;
        free(copy);
    }
}
