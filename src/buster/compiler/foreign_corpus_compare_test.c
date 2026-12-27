// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

//
// The comparison of link-foreign's output with a reference linker's for test-foreign-corpus (foreign_corpus_test.c, which
// includes this file and says what must agree). It takes outputs of any size, as both are mapped files:
//
//   1. Rows: a record per symbol, dynamic symbol, dynamic relocation and line of the dynamic section, whose names stay in
//      the file, with a hash of everything that is compared (foreign_corpus_add).
//   2. Cancelling: both sides' hashes are sorted, and equal rows cancel as multisets (foreign_corpus_sides_match).
//   3. Rules: a row that one side has alone is a failure, unless foreign_corpus_reason knows it as the reference linker's
//      own valid choice. The rules look at the other side's rows of the same name among those left.
//
// Two rules need evidence, which link-foreign's and lld's --trace gives: a definition that one side has alone passes only
// if a file that this side alone loaded defines it (foreign_corpus_evidence).

typedef enum ForeignCorpusCategory
{
    FOREIGN_CORPUS_SYMBOLS,
    FOREIGN_CORPUS_DYNAMIC,
    FOREIGN_CORPUS_VERSIONS,
    FOREIGN_CORPUS_RELOCATIONS,
} ForeignCorpusCategory;

// Where a symbol row's symbol is. A dynamic symbol's hidden version is a place of its own.
typedef enum ForeignCorpusPlace
{
    FOREIGN_CORPUS_UNDEFINED,
    FOREIGN_CORPUS_ABSOLUTE,
    FOREIGN_CORPUS_DEFINED,
    FOREIGN_CORPUS_DEFINED_HIDDEN,
    // An IRELATIVE relocation's: a GOT slot, or a pointer in the image's data.
    FOREIGN_CORPUS_IN_GOT,
    FOREIGN_CORPUS_IN_DATA,
} ForeignCorpusPlace;

// The classes of the dynamic relocations (ForeignCorpusRow.type).
typedef enum ForeignCorpusClass
{
    FOREIGN_CORPUS_CLASS_NONE,
    FOREIGN_CORPUS_CLASS_SLOT,
    FOREIGN_CORPUS_CLASS_COPY,
    FOREIGN_CORPUS_CLASS_ABSOLUTE,
    FOREIGN_CORPUS_CLASS_TPOFF,
    FOREIGN_CORPUS_CLASS_DTPMOD,
    FOREIGN_CORPUS_CLASS_DTPOFF,
    FOREIGN_CORPUS_CLASS_IRELATIVE,
    FOREIGN_CORPUS_CLASS_OTHER,
} ForeignCorpusClass;

static const char* const foreign_corpus_places[] = { "undefined", "absolute", "defined", "defined, hidden", "in the GOT", "in the data" };
static const char* const foreign_corpus_classes[] = { "none", "slot", "copy", "absolute", "tpoff", "dtpmod", "dtpoff", "irelative", "other" };

// One thing that both outputs must have: `name` and the fields of its category, 0 or "" where it has none.
typedef struct ForeignCorpusRow ForeignCorpusRow;
struct ForeignCorpusRow
{
    uint64_t hash;
    const char* name;
    const char* version;
    const char* library;
    uint64_t size;
    uint8_t binding;
    uint8_t type;
    uint8_t visibility;
    uint8_t place;
};

typedef struct ForeignCorpusKey ForeignCorpusKey;
struct ForeignCorpusKey
{
    uint64_t hash;
    uint64_t row;
};

// One side's rows; once they are matched, their hashes in order and the rows left, in the order of their names.
typedef struct ForeignCorpusRows ForeignCorpusRows;
struct ForeignCorpusRows
{
    ForeignCorpusRow* rows;
    uint64_t count;
    uint64_t capacity;
    ForeignCorpusKey* keys;
    const ForeignCorpusRow** left;
    uint64_t left_count;
    bool overflow;
};

// A hash of its own, not the linker's: a pair of names that the linker's hash confuses must not cancel here.
static uint64_t foreign_corpus_mix(uint64_t hash, uint64_t value)
{
    const unsigned __int128 product = (unsigned __int128)(hash ^ value ^ 0x9e3779b97f4a7c15ull) * 0xd6e8feb86659fd93ull;
    return (uint64_t)product ^ (uint64_t)(product >> 64);
}

static uint64_t foreign_corpus_hash(uint64_t hash, const char* text, uint64_t length)
{
    uint64_t result = foreign_corpus_mix(hash, length);
    for (uint64_t at = 0; at < length; at += sizeof(uint64_t))
    {
        uint64_t word = 0;
        memcpy(&word, text + at, length - at < sizeof(word) ? length - at : sizeof(word));
        result = foreign_corpus_mix(result, word);
    }
    return result;
}

static uint64_t foreign_corpus_name_hash(const char* name)
{
    return foreign_corpus_hash(1, name, strlen(name));
}

static uint64_t foreign_corpus_row_hash(const ForeignCorpusRow* row)
{
    uint64_t result = foreign_corpus_name_hash(row->name);
    result = foreign_corpus_hash(result, row->version, strlen(row->version));
    result = foreign_corpus_hash(result, row->library, strlen(row->library));
    result = foreign_corpus_mix(result, row->size);
    return foreign_corpus_mix(result, (uint64_t)row->binding | (uint64_t)row->type << 8 | (uint64_t)row->visibility << 16 | (uint64_t)row->place << 24);
}

static ForeignCorpusRows foreign_corpus_rows(uint64_t capacity, Arena* arena)
{
    ForeignCorpusRows result = { .rows = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusRow, capacity + 1), .capacity = capacity };
    result.overflow = result.rows == 0;
    return result;
}

static void foreign_corpus_add(ForeignCorpusRows* rows, ForeignCorpusRow row)
{
    if (!rows->overflow && rows->count < rows->capacity)
    {
        row.version = row.version != 0 ? row.version : "";
        row.library = row.library != 0 ? row.library : "";
        row.hash = foreign_corpus_row_hash(&row);
        rows->rows[rows->count] = row;
        rows->count += 1;
    }
    else
    {
        rows->overflow = true;
    }
}

// Sorts keys by their hashes, 16 bits at a time.
static void foreign_corpus_sort_keys(ForeignCorpusKey* keys, ForeignCorpusKey* scratch, uint64_t count, uint64_t* counts)
{
    for (uint32_t pass = 0; pass < 4; pass += 1)
    {
        const uint32_t shift = pass * 16;
        memset(counts, 0, 65536 * sizeof(uint64_t));
        for (uint64_t i = 0; i < count; i += 1)
        {
            counts[(keys[i].hash >> shift) & 0xffff] += 1;
        }
        uint64_t begin = 0;
        for (uint32_t digit = 0; digit < 65536; digit += 1)
        {
            const uint64_t size = counts[digit];
            counts[digit] = begin;
            begin += size;
        }
        for (uint64_t i = 0; i < count; i += 1)
        {
            const uint32_t digit = (uint32_t)(keys[i].hash >> shift) & 0xffff;
            scratch[counts[digit]] = keys[i];
            counts[digit] += 1;
        }
        ForeignCorpusKey* sorted = scratch;
        scratch = keys;
        keys = sorted;
    }
}

static int foreign_corpus_compare_left(const void* a, const void* b)
{
    const ForeignCorpusRow* left = *(const ForeignCorpusRow* const*)a;
    const ForeignCorpusRow* right = *(const ForeignCorpusRow* const*)b;
    const int order = strcmp(left->name, right->name);
    return order != 0 ? order : (left->hash > right->hash) - (left->hash < right->hash);
}

// Sorts both sides' rows by their hashes, and leaves in each the rows that the other hasn't, as multisets.
static bool foreign_corpus_match(ForeignCorpusRows* ours, ForeignCorpusRows* theirs, Arena* arena)
{
    ForeignCorpusRows* sides[2] = { ours, theirs };
    bool result = !ours->overflow && !theirs->overflow;
    for (uint32_t s = 0; result && s < 2; s += 1)
    {
        ForeignCorpusRows* side = sides[s];
        side->keys = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusKey, side->count + 1);
        side->left = BUSTER_ARENA_PUSH_ARRAY(arena, const ForeignCorpusRow*, side->count + 1);
        side->left_count = 0;
        const uint64_t mark = arena->length;
        ForeignCorpusKey* scratch = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusKey, side->count + 1);
        uint64_t* counts = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, 65536);
        result = side->keys != 0 && side->left != 0 && scratch != 0 && counts != 0;
        for (uint64_t i = 0; result && i < side->count; i += 1)
        {
            side->keys[i] = (ForeignCorpusKey){ .hash = side->rows[i].hash, .row = i };
        }
        if (result)
        {
            foreign_corpus_sort_keys(side->keys, scratch, side->count, counts);
        }
        arena_pop_to(arena, mark);
    }
    uint64_t at[2] = { 0, 0 };
    while (result && (at[0] < ours->count || at[1] < theirs->count))
    {
        const uint64_t our_hash = at[0] < ours->count ? ours->keys[at[0]].hash : UINT64_MAX;
        const uint64_t their_hash = at[1] < theirs->count ? theirs->keys[at[1]].hash : UINT64_MAX;
        const bool take_ours = at[0] < ours->count && (at[1] == theirs->count || our_hash <= their_hash);
        const bool take_theirs = at[1] < theirs->count && (at[0] == ours->count || their_hash <= our_hash);
        if (take_ours && !take_theirs)
        {
            ours->left[ours->left_count] = &ours->rows[ours->keys[at[0]].row];
            ours->left_count += 1;
        }
        else if (take_theirs && !take_ours)
        {
            theirs->left[theirs->left_count] = &theirs->rows[theirs->keys[at[1]].row];
            theirs->left_count += 1;
        }
        at[0] += take_ours ? 1 : 0;
        at[1] += take_theirs ? 1 : 0;
    }
    for (uint32_t s = 0; result && s < 2; s += 1)
    {
        qsort(sides[s]->left, sides[s]->left_count, sizeof(sides[s]->left[0]), foreign_corpus_compare_left);
    }
    return result;
}

// Whether a side has a row, matched or not.
static bool foreign_corpus_has_row(const ForeignCorpusRows* rows, uint64_t hash)
{
    uint64_t begin = 0;
    uint64_t end = rows->count;
    while (begin < end)
    {
        const uint64_t middle = begin + (end - begin) / 2;
        begin = rows->keys[middle].hash < hash ? middle + 1 : begin;
        end = rows->keys[middle].hash < hash ? end : middle;
    }
    return begin < rows->count && rows->keys[begin].hash == hash;
}

// A side's first row left whose name isn't before `name`.
static uint64_t foreign_corpus_first_named(const ForeignCorpusRows* rows, const char* name)
{
    uint64_t begin = 0;
    uint64_t end = rows->left_count;
    while (begin < end)
    {
        const uint64_t middle = begin + (end - begin) / 2;
        const bool before = strcmp(rows->left[middle]->name, name) < 0;
        begin = before ? middle + 1 : begin;
        end = before ? end : middle;
    }
    return begin;
}

static const char* foreign_corpus_string(const DynamicTestImage* image, const Elf64_Shdr* strings, uint64_t offset)
{
    const char* bytes = (const char*)dynamic_test_bytes(image, strings);
    return bytes != 0 && offset < strings->sh_size ? bytes + offset : "";
}

// A symbol table of an image with its strings.
typedef struct ForeignCorpusTable ForeignCorpusTable;
struct ForeignCorpusTable
{
    const Elf64_Sym* symbols;
    uint64_t count;
    const Elf64_Shdr* strings;
};

static ForeignCorpusTable foreign_corpus_table(const DynamicTestImage* image, const char* name)
{
    const Elf64_Shdr* table = dynamic_test_section(image, name);
    const Elf64_Shdr* strings = table != 0 && table->sh_link < image->header->e_shnum ? &image->section_headers[table->sh_link] : 0;
    const bool ready = strings != 0 && strings->sh_offset + strings->sh_size <= image->file.length;
    return (ForeignCorpusTable){
        .symbols = ready ? (const Elf64_Sym*)dynamic_test_bytes(image, table) : 0,
        .count = ready ? table->sh_size / sizeof(Elf64_Sym) : 0,
        .strings = ready ? strings : 0,
    };
}

static const char* foreign_corpus_symbol_name(const DynamicTestImage* image, const ForeignCorpusTable* table, uint64_t index)
{
    return index < table->count ? foreign_corpus_string(image, table->strings, table->symbols[index].st_name) : "";
}

// .symtab's rows, but bookkeeping and the linkers' own names.
static ForeignCorpusRows foreign_corpus_symbols(const DynamicTestImage* image, Arena* arena)
{
    const ForeignCorpusTable table = foreign_corpus_table(image, ".symtab");
    ForeignCorpusRows result = foreign_corpus_rows(table.count, arena);
    for (uint64_t i = 1; i < table.count; i += 1)
    {
        const Elf64_Sym* symbol = &table.symbols[i];
        const uint8_t type = ELF64_ST_TYPE(symbol->st_info);
        const char* name = foreign_corpus_symbol_name(image, &table, i);
        if (type != STT_FILE && type != STT_SECTION && name[0] != 0 && !foreign_corpus_synthesized(name))
        {
            const bool defined = symbol->st_shndx != SHN_UNDEF;
            foreign_corpus_add(&result, (ForeignCorpusRow){
                                            .name = name,
                                            .size = defined ? (uint64_t)symbol->st_size : 0,
                                            .binding = ELF64_ST_BIND(symbol->st_info),
                                            .type = type,
                                            .visibility = ELF64_ST_VISIBILITY(symbol->st_other),
                                            .place = !defined ? FOREIGN_CORPUS_UNDEFINED : symbol->st_shndx == SHN_ABS ? FOREIGN_CORPUS_ABSOLUTE : FOREIGN_CORPUS_DEFINED,
                                        });
        }
    }
    return result;
}

// An output as dynamic_test_image reads one, but a static executable (ET_EXEC) too, which it doesn't take.
static DynamicTestImage foreign_corpus_image(String8 file)
{
    DynamicTestImage result = { .file = file };
    const Elf64_Ehdr* header = (const Elf64_Ehdr*)file.pointer;
    result.valid = file.length >= sizeof(Elf64_Ehdr) && memcmp(header->e_ident, ELFMAG, SELFMAG) == 0 && header->e_ident[EI_CLASS] == ELFCLASS64 &&
                   (header->e_type == ET_DYN || header->e_type == ET_EXEC) && header->e_machine == EM_X86_64 &&
                   header->e_phoff + header->e_phnum * sizeof(Elf64_Phdr) <= file.length && header->e_shoff + header->e_shnum * sizeof(Elf64_Shdr) <= file.length &&
                   header->e_shstrndx < header->e_shnum;
    if (result.valid)
    {
        result.header = header;
        result.program_headers = (const Elf64_Phdr*)(file.pointer + header->e_phoff);
        result.section_headers = (const Elf64_Shdr*)(file.pointer + header->e_shoff);
        const Elf64_Shdr* names = &result.section_headers[header->e_shstrndx];
        result.valid = names->sh_offset + names->sh_size <= file.length;
        result.names = file.pointer + names->sh_offset;
    }
    return result;
}

// A version by its index in .gnu.version: its name, and the library that a needed one comes from ("" for one of the
// output's own).
typedef struct ForeignCorpusVersion ForeignCorpusVersion;
struct ForeignCorpusVersion
{
    const char* name;
    const char* library;
};

// An image's versions, from .gnu.version_r and .gnu.version_d, by index (none for the indices without one).
typedef struct ForeignCorpusVersions ForeignCorpusVersions;
struct ForeignCorpusVersions
{
    const Elf64_Half* indices;
    uint64_t index_count;
    ForeignCorpusVersion* versions;
    uint32_t count;
};

static void foreign_corpus_set_version(ForeignCorpusVersions* versions, uint32_t index, const char* name, const char* library)
{
    if (index > VER_NDX_GLOBAL && index < versions->count)
    {
        versions->versions[index] = (ForeignCorpusVersion){ .name = name, .library = library };
    }
}

static ForeignCorpusVersions foreign_corpus_versions(const DynamicTestImage* image, Arena* arena)
{
    ForeignCorpusVersions result = { .count = 0x8000 };
    const Elf64_Shdr* indices = dynamic_test_section(image, ".gnu.version");
    const Elf64_Shdr* strings = dynamic_test_section(image, ".dynstr");
    result.indices = (const Elf64_Half*)dynamic_test_bytes(image, indices);
    result.index_count = result.indices != 0 ? indices->sh_size / sizeof(Elf64_Half) : 0;
    result.versions = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusVersion, result.count);
    result.count = result.versions != 0 ? result.count : 0;
    for (uint32_t v = 0; v < result.count; v += 1)
    {
        result.versions[v] = (ForeignCorpusVersion){ .name = "", .library = "" };
    }
    const Elf64_Shdr* needs = dynamic_test_section(image, ".gnu.version_r");
    const uint8_t* need = strings != 0 ? dynamic_test_bytes(image, needs) : 0;
    uint64_t offset = 0;
    for (uint32_t entry = 0; need != 0 && entry < needs->sh_info && offset + sizeof(Elf64_Verneed) <= needs->sh_size; entry += 1)
    {
        Elf64_Verneed file;
        memcpy(&file, need + offset, sizeof(file));
        uint64_t aux = offset + file.vn_aux;
        for (uint32_t a = 0; a < file.vn_cnt && aux + sizeof(Elf64_Vernaux) <= needs->sh_size; a += 1)
        {
            Elf64_Vernaux version;
            memcpy(&version, need + aux, sizeof(version));
            foreign_corpus_set_version(&result, version.vna_other & 0x7fff, foreign_corpus_string(image, strings, version.vna_name),
                                       foreign_corpus_string(image, strings, file.vn_file));
            aux += version.vna_next;
        }
        offset += file.vn_next;
    }
    // An own version's name is its first Verdaux's; the others name the versions that it follows. The base version is
    // the output itself.
    const Elf64_Shdr* definitions = dynamic_test_section(image, ".gnu.version_d");
    const uint8_t* definition = strings != 0 ? dynamic_test_bytes(image, definitions) : 0;
    offset = 0;
    for (uint32_t entry = 0; definition != 0 && entry < definitions->sh_info && offset + sizeof(Elf64_Verdef) <= definitions->sh_size; entry += 1)
    {
        Elf64_Verdef own;
        Elf64_Verdaux name = { 0 };
        memcpy(&own, definition + offset, sizeof(own));
        const bool inside = own.vd_cnt != 0 && offset + own.vd_aux + sizeof(name) <= definitions->sh_size;
        if (inside && (own.vd_flags & VER_FLG_BASE) == 0)
        {
            memcpy(&name, definition + offset + own.vd_aux, sizeof(name));
            foreign_corpus_set_version(&result, own.vd_ndx & 0x7fff, foreign_corpus_string(image, strings, name.vda_name), "");
        }
        offset += own.vd_next;
    }
    return result;
}

// The version of .dynsym's entry `index`, and whether it is hidden: one that a reference gets only by naming it.
static ForeignCorpusVersion foreign_corpus_version(const ForeignCorpusVersions* versions, uint64_t index, bool* hidden)
{
    const Elf64_Half value = index < versions->index_count ? versions->indices[index] : 0;
    const uint32_t version = value & 0x7fff;
    *hidden = (value & 0x8000) != 0;
    return version < versions->count ? versions->versions[version] : (ForeignCorpusVersion){ .name = "", .library = "" };
}

// .dynsym's rows: an export with its version, which is the default one or hidden, and an import with its version and the
// library that the version comes from. mold leaves out a weak undefined name that nothing defines and that has no version,
// which `weak_undefined` counts apart.
static ForeignCorpusRows foreign_corpus_dynamic_symbols(const DynamicTestImage* image, const ForeignCorpusVersions* versions, uint64_t* weak_undefined, Arena* arena)
{
    const ForeignCorpusTable table = foreign_corpus_table(image, ".dynsym");
    ForeignCorpusRows result = foreign_corpus_rows(table.count, arena);
    for (uint64_t i = 1; i < table.count; i += 1)
    {
        const Elf64_Sym* symbol = &table.symbols[i];
        bool hidden = false;
        const ForeignCorpusVersion version = foreign_corpus_version(versions, i, &hidden);
        const bool defined = symbol->st_shndx != SHN_UNDEF;
        if (!defined && ELF64_ST_BIND(symbol->st_info) == STB_WEAK && version.name[0] == 0)
        {
            *weak_undefined += 1;
        }
        else
        {
            foreign_corpus_add(&result, (ForeignCorpusRow){
                                            .name = foreign_corpus_symbol_name(image, &table, i),
                                            .version = version.name,
                                            .library = version.library,
                                            .place = !defined ? FOREIGN_CORPUS_UNDEFINED : hidden ? FOREIGN_CORPUS_DEFINED_HIDDEN : FOREIGN_CORPUS_DEFINED,
                                        });
        }
    }
    return result;
}

// The sections of the dynamic relocations the comparison reads: a static executable's IRELATIVE ones are in .rela.iplt
// (link-foreign's, as GNU ld's) or .rela.plt.
static const char* const foreign_corpus_relocation_sections[] = { ".rela.dyn", ".rela.plt", ".rela.iplt" };

// An IRELATIVE relocation: the place it writes and its addend, the IFUNC's resolver.
typedef struct ForeignCorpusIrelative ForeignCorpusIrelative;
struct ForeignCorpusIrelative
{
    uint64_t destination;
    uint64_t resolver;
};

// A name that .symtab gives a resolver's address, with the name's hash.
typedef struct ForeignCorpusResolver ForeignCorpusResolver;
struct ForeignCorpusResolver
{
    uint64_t address;
    uint64_t hash;
    const char* name;
};

// An image's IRELATIVE relocations by the places they write, and its resolvers' names: by address, and the names' hashes
// in order.
typedef struct ForeignCorpusResolvers ForeignCorpusResolvers;
struct ForeignCorpusResolvers
{
    ForeignCorpusIrelative* irelatives;
    uint64_t count;
    ForeignCorpusResolver* at;
    uint64_t* names;
    uint64_t name_count;
};

static int foreign_corpus_compare_addresses(const void* a, const void* b)
{
    const uint64_t left = *(const uint64_t*)a;
    const uint64_t right = *(const uint64_t*)b;
    return (left > right) - (left < right);
}

static int foreign_corpus_compare_resolvers(const void* a, const void* b)
{
    const ForeignCorpusResolver* left = a;
    const ForeignCorpusResolver* right = b;
    const int order = foreign_corpus_compare_addresses(&left->address, &right->address);
    return order != 0 ? order : strcmp(left->name, right->name);
}

// The allocated section that holds `address`, or 0.
static const Elf64_Shdr* foreign_corpus_section_at(const DynamicTestImage* image, uint64_t address)
{
    const Elf64_Shdr* result = 0;
    for (uint32_t i = 1; result == 0 && i < image->header->e_shnum; i += 1)
    {
        const Elf64_Shdr* section = &image->section_headers[i];
        const bool holds = (section->sh_flags & SHF_ALLOC) != 0 && address >= section->sh_addr && address - section->sh_addr < section->sh_size;
        // .tbss takes no addresses of its own.
        result = holds && !(section->sh_type == SHT_NOBITS && (section->sh_flags & SHF_TLS) != 0) ? section : 0;
    }
    return result;
}

// Whether `address` is in a GOT section (.got or .got.plt) rather than in the image's data.
static bool foreign_corpus_in_got(const DynamicTestImage* image, uint64_t address)
{
    const Elf64_Shdr* section = foreign_corpus_section_at(image, address);
    return section != 0 && strncmp(image->names + section->sh_name, ".got", 4) == 0;
}

static ForeignCorpusResolvers foreign_corpus_resolvers(const DynamicTestImage* image, Arena* arena)
{
    ForeignCorpusResolvers result = { 0 };
    uint64_t capacity = 0;
    for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(foreign_corpus_relocation_sections); s += 1)
    {
        const Elf64_Shdr* section = dynamic_test_section(image, foreign_corpus_relocation_sections[s]);
        const Elf64_Rela* entries = (const Elf64_Rela*)dynamic_test_bytes(image, section);
        for (uint64_t i = 0; entries != 0 && i < section->sh_size / sizeof(Elf64_Rela); i += 1)
        {
            capacity += ELF64_R_TYPE(entries[i].r_info) == R_X86_64_IRELATIVE ? 1 : 0;
        }
    }
    result.irelatives = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusIrelative, capacity + 1);
    uint64_t* addresses = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, capacity + 1);
    for (uint32_t s = 0; result.irelatives != 0 && addresses != 0 && s < BUSTER_ARRAY_LENGTH(foreign_corpus_relocation_sections); s += 1)
    {
        const Elf64_Shdr* section = dynamic_test_section(image, foreign_corpus_relocation_sections[s]);
        const Elf64_Rela* entries = (const Elf64_Rela*)dynamic_test_bytes(image, section);
        for (uint64_t i = 0; entries != 0 && i < section->sh_size / sizeof(Elf64_Rela); i += 1)
        {
            if (ELF64_R_TYPE(entries[i].r_info) == R_X86_64_IRELATIVE)
            {
                result.irelatives[result.count] = (ForeignCorpusIrelative){ .destination = entries[i].r_offset, .resolver = (uint64_t)entries[i].r_addend };
                addresses[result.count] = (uint64_t)entries[i].r_addend;
                result.count += 1;
            }
        }
    }
    if (addresses != 0 && result.irelatives != 0)
    {
        qsort(addresses, result.count, sizeof(uint64_t), foreign_corpus_compare_addresses);
        qsort(result.irelatives, result.count, sizeof(ForeignCorpusIrelative), foreign_corpus_compare_addresses);
    }
    // The first pass counts the names, the second keeps them.
    const ForeignCorpusTable table = foreign_corpus_table(image, ".symtab");
    for (uint32_t pass = 0; result.count != 0 && pass < 2; pass += 1)
    {
        uint64_t found = 0;
        for (uint64_t i = 1; i < table.count; i += 1)
        {
            const Elf64_Sym* symbol = &table.symbols[i];
            const uint8_t type = ELF64_ST_TYPE(symbol->st_info);
            const char* name = foreign_corpus_symbol_name(image, &table, i);
            const uint64_t value = symbol->st_value;
            if (type != STT_FILE && type != STT_SECTION && symbol->st_shndx != SHN_UNDEF && symbol->st_shndx != SHN_ABS && name[0] != 0 &&
                bsearch(&value, addresses, result.count, sizeof(uint64_t), foreign_corpus_compare_addresses) != 0)
            {
                if (pass != 0 && result.at != 0 && result.names != 0)
                {
                    const uint64_t hash = foreign_corpus_name_hash(name);
                    result.at[found] = (ForeignCorpusResolver){ .address = value, .hash = hash, .name = name };
                    result.names[found] = hash;
                }
                found += 1;
            }
        }
        if (pass == 0)
        {
            result.at = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusResolver, found + 1);
            result.names = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, found + 1);
        }
        result.name_count = result.at != 0 && result.names != 0 ? found : 0;
    }
    if (result.name_count != 0)
    {
        qsort(result.at, result.name_count, sizeof(ForeignCorpusResolver), foreign_corpus_compare_resolvers);
        qsort(result.names, result.name_count, sizeof(uint64_t), foreign_corpus_compare_addresses);
    }
    return result;
}

// The name a row gives the resolver at `address`: of the names the image gives it (`own`), the first that the other
// image gives one of its resolvers too (`other`), so that the two name a resolver alike though a linker moved some of
// its names to the IFUNC's stub (lld an IFUNC whose address is taken, mold every IFUNC of a static executable); else
// its first name, or none.
static const char* foreign_corpus_resolver_name(const ForeignCorpusResolvers* own, const ForeignCorpusResolvers* other, uint64_t address)
{
    const char* first = 0;
    const char* shared = 0;
    for (uint64_t i = 0; shared == 0 && i < own->name_count; i += 1)
    {
        const ForeignCorpusResolver* resolver = &own->at[i];
        const bool here = resolver->address == address;
        first = first == 0 && here ? resolver->name : first;
        const bool both = here && other->name_count != 0 &&
                          bsearch(&resolver->hash, other->names, other->name_count, sizeof(uint64_t), foreign_corpus_compare_addresses) != 0;
        shared = both ? resolver->name : 0;
    }
    return shared != 0 ? shared : first != 0 ? first : "";
}

// Whether each of an image's IRELATIVE relocations writes a place of its own.
static bool foreign_corpus_distinct(const ForeignCorpusResolvers* resolvers)
{
    bool result = resolvers->irelatives != 0;
    for (uint64_t i = 1; result && i < resolvers->count; i += 1)
    {
        result = resolvers->irelatives[i].destination != resolvers->irelatives[i - 1].destination;
    }
    return result;
}

static ForeignCorpusClass foreign_corpus_class(uint32_t type)
{
    return type == R_X86_64_GLOB_DAT || type == R_X86_64_JUMP_SLOT                             ? FOREIGN_CORPUS_CLASS_SLOT :
           type == R_X86_64_COPY                                                                 ? FOREIGN_CORPUS_CLASS_COPY :
           type == R_X86_64_64                                                                     ? FOREIGN_CORPUS_CLASS_ABSOLUTE :
           type == R_X86_64_TPOFF64                                                                 ? FOREIGN_CORPUS_CLASS_TPOFF :
           type == R_X86_64_DTPMOD64                                                                 ? FOREIGN_CORPUS_CLASS_DTPMOD :
           type == R_X86_64_DTPOFF64                                                                 ? FOREIGN_CORPUS_CLASS_DTPOFF :
           type == R_X86_64_IRELATIVE                                                                 ? FOREIGN_CORPUS_CLASS_IRELATIVE :
           type == R_X86_64_NONE || type == R_X86_64_RELATIVE ? FOREIGN_CORPUS_CLASS_NONE : FOREIGN_CORPUS_CLASS_OTHER;
}

// How many relative relocations an image has, RELATIVE entries and those RELR's words encode; and in `entries` how many
// dynamic relocations of every kind.
static uint64_t foreign_corpus_relative(const DynamicTestImage* image, uint64_t* entries)
{
    uint64_t result = 0;
    *entries = 0;
    for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(foreign_corpus_relocation_sections); s += 1)
    {
        const Elf64_Shdr* section = dynamic_test_section(image, foreign_corpus_relocation_sections[s]);
        const Elf64_Rela* relocations = (const Elf64_Rela*)dynamic_test_bytes(image, section);
        const uint64_t count = relocations != 0 ? section->sh_size / sizeof(Elf64_Rela) : 0;
        for (uint64_t i = 0; i < count; i += 1)
        {
            result += ELF64_R_TYPE(relocations[i].r_info) == R_X86_64_RELATIVE ? 1 : 0;
        }
        *entries += count;
    }
    const Elf64_Shdr* relr = dynamic_test_section(image, ".relr.dyn");
    const uint64_t* words = (const uint64_t*)dynamic_test_bytes(image, relr);
    for (uint64_t i = 0; words != 0 && i < relr->sh_size / sizeof(uint64_t); i += 1)
    {
        result += (words[i] & 1) == 0 ? 1 : (uint64_t)__builtin_popcountll(words[i] >> 1);
    }
    *entries += result;
    return result;
}

// The dynamic relocations' rows: the class and the name for each that names a symbol, and for each IRELATIVE one its
// resolver's name (foreign_corpus_resolver_name) and whether it writes a GOT slot or a pointer in the image's data. The
// slots of weak undefined names without a version are left out, and with `without_weak` every relocation to one: mold has
// neither the names nor relocations to them, as the address of what isn't there is 0 without one.
static ForeignCorpusRows foreign_corpus_relocations(const DynamicTestImage* image, const ForeignCorpusVersions* versions, const ForeignCorpusResolvers* own,
                                                    const ForeignCorpusResolvers* other, bool without_weak, uint64_t capacity, Arena* arena)
{
    const ForeignCorpusTable table = foreign_corpus_table(image, ".dynsym");
    ForeignCorpusRows result = foreign_corpus_rows(capacity, arena);
    for (uint32_t s = 0; s < BUSTER_ARRAY_LENGTH(foreign_corpus_relocation_sections); s += 1)
    {
        const Elf64_Shdr* section = dynamic_test_section(image, foreign_corpus_relocation_sections[s]);
        const Elf64_Rela* entries = (const Elf64_Rela*)dynamic_test_bytes(image, section);
        for (uint64_t i = 0; entries != 0 && i < section->sh_size / sizeof(Elf64_Rela); i += 1)
        {
            const ForeignCorpusClass class = foreign_corpus_class(ELF64_R_TYPE(entries[i].r_info));
            const uint64_t symbol = ELF64_R_SYM(entries[i].r_info);
            bool hidden = false;
            const bool weak = (class == FOREIGN_CORPUS_CLASS_SLOT || without_weak) && symbol != 0 && symbol < table.count && table.symbols[symbol].st_shndx == SHN_UNDEF &&
                              ELF64_ST_BIND(table.symbols[symbol].st_info) == STB_WEAK && foreign_corpus_version(versions, symbol, &hidden).name[0] == 0;
            if (class == FOREIGN_CORPUS_CLASS_IRELATIVE)
            {
                foreign_corpus_add(&result, (ForeignCorpusRow){
                                                .name = foreign_corpus_resolver_name(own, other, (uint64_t)entries[i].r_addend),
                                                .type = (uint8_t)class,
                                                .place = foreign_corpus_in_got(image, entries[i].r_offset) ? FOREIGN_CORPUS_IN_GOT : FOREIGN_CORPUS_IN_DATA,
                                            });
            }
            else if (class != FOREIGN_CORPUS_CLASS_NONE && !weak)
            {
                foreign_corpus_add(&result, (ForeignCorpusRow){ .name = symbol != 0 ? foreign_corpus_symbol_name(image, &table, symbol) : "", .type = (uint8_t)class });
            }
        }
    }
    return result;
}

// An IFUNC's stub: a jmp through a slot that an IRELATIVE relocation writes, and its resolver.
typedef struct ForeignCorpusStub ForeignCorpusStub;
struct ForeignCorpusStub
{
    uint64_t address;
    uint64_t resolver;
};

// The pointer at `place` that a relative relocation gives `value`, if it is to an IFUNC's stub outside the GOT: a row for
// it as for an IRELATIVE relocation in the data.
static void foreign_corpus_stub_pointer(const DynamicTestImage* image, const ForeignCorpusResolvers* own, const ForeignCorpusResolvers* other,
                                        const ForeignCorpusStub* stubs, uint64_t count, uint64_t place, uint64_t value, ForeignCorpusRows* rows)
{
    const ForeignCorpusStub* stub = count != 0 ? bsearch(&value, stubs, count, sizeof(ForeignCorpusStub), foreign_corpus_compare_addresses) : 0;
    if (stub != 0 && !foreign_corpus_in_got(image, place))
    {
        foreign_corpus_add(rows, (ForeignCorpusRow){
                                     .name = foreign_corpus_resolver_name(own, other, stub->resolver),
                                     .type = FOREIGN_CORPUS_CLASS_IRELATIVE,
                                     .place = FOREIGN_CORPUS_IN_DATA,
                                 });
    }
}

// The pointers outside the GOT that an image relocates relative to an IFUNC's stub, the IFUNC's address where a fixup
// other than a call or a GOT load takes it: a row for each into `rows`, as mold writes such a pointer, an IRELATIVE
// relocation of its own. The stubs are the jmps through IRELATIVE relocations' slots in the executable sections named for
// the PLT (link-foreign's .iplt and .plt.got).
static void foreign_corpus_stub_pointers(const DynamicTestImage* image, const ForeignCorpusResolvers* own, const ForeignCorpusResolvers* other, Arena* arena,
                                         ForeignCorpusRows* rows)
{
    const uint64_t mark = arena->length;
    ForeignCorpusStub* stubs = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusStub, own->count + 1);
    uint64_t count = 0;
    for (uint32_t i = 1; stubs != 0 && own->count != 0 && i < image->header->e_shnum; i += 1)
    {
        const Elf64_Shdr* section = &image->section_headers[i];
        const uint8_t* bytes = (section->sh_flags & SHF_EXECINSTR) != 0 && section->sh_type == SHT_PROGBITS && strstr(image->names + section->sh_name, "plt") != 0 &&
                                       section->sh_offset + section->sh_size <= image->file.length ?
                                   dynamic_test_bytes(image, section) :
                                   0;
        for (uint64_t k = 0; bytes != 0 && k + 6 <= section->sh_size; k += 1)
        {
            int32_t displacement = 0;
            memcpy(&displacement, bytes + k + 2, sizeof(displacement));
            const uint64_t slot = section->sh_addr + k + 6 + (uint64_t)(int64_t)displacement;
            const ForeignCorpusIrelative* irelative =
                bytes[k] == 0xff && bytes[k + 1] == 0x25 ? bsearch(&slot, own->irelatives, own->count, sizeof(ForeignCorpusIrelative), foreign_corpus_compare_addresses) : 0;
            if (irelative != 0 && count < own->count)
            {
                stubs[count] = (ForeignCorpusStub){ .address = section->sh_addr + k, .resolver = irelative->resolver };
                count += 1;
            }
        }
    }
    if (count != 0)
    {
        qsort(stubs, count, sizeof(ForeignCorpusStub), foreign_corpus_compare_addresses);
    }
    const Elf64_Shdr* section = dynamic_test_section(image, ".rela.dyn");
    const Elf64_Rela* entries = (const Elf64_Rela*)dynamic_test_bytes(image, section);
    for (uint64_t i = 0; count != 0 && entries != 0 && i < section->sh_size / sizeof(Elf64_Rela); i += 1)
    {
        if (ELF64_R_TYPE(entries[i].r_info) == R_X86_64_RELATIVE)
        {
            foreign_corpus_stub_pointer(image, own, other, stubs, count, entries[i].r_offset, (uint64_t)entries[i].r_addend, rows);
        }
    }
    // RELR's places: an even word is one, and an odd word's bits 1 to 63 mark those of the 63 words after the last.
    const Elf64_Shdr* relr = dynamic_test_section(image, ".relr.dyn");
    const uint64_t* words = (const uint64_t*)dynamic_test_bytes(image, relr);
    const Elf64_Shdr* holder = 0;
    uint64_t base = 0;
    for (uint64_t i = 0; count != 0 && words != 0 && i < relr->sh_size / sizeof(uint64_t); i += 1)
    {
        const bool address = (words[i] & 1) == 0;
        for (uint32_t bit = 0; bit < (address ? 1u : 63u); bit += 1)
        {
            const uint64_t place = address ? words[i] : base + bit * sizeof(uint64_t);
            if (address || ((words[i] >> (bit + 1)) & 1) != 0)
            {
                // The places come in order: the section of the one before holds most.
                holder = holder != 0 && place >= holder->sh_addr && place - holder->sh_addr < holder->sh_size ? holder : foreign_corpus_section_at(image, place);
                uint64_t value = 0;
                if (holder != 0 && holder->sh_type != SHT_NOBITS && place - holder->sh_addr + sizeof(value) <= holder->sh_size &&
                    holder->sh_offset + holder->sh_size <= image->file.length)
                {
                    memcpy(&value, dynamic_test_bytes(image, holder) + (place - holder->sh_addr), sizeof(value));
                    foreign_corpus_stub_pointer(image, own, other, stubs, count, place, value, rows);
                }
            }
        }
        base = address ? words[i] + sizeof(uint64_t) : base + 63 * sizeof(uint64_t);
    }
    arena_pop_to(arena, mark);
}

// A line of text as a row, copied into the arena.
static __attribute__((format(printf, 3, 4))) void foreign_corpus_add_text(ForeignCorpusRows* rows, Arena* arena, const char* format, ...)
{
    char text[4096];
    va_list list;
    va_start(list, format);
    const int length = vsnprintf(text, sizeof(text), format, list);
    va_end(list);
    char* copy = length >= 0 && (uint64_t)length < sizeof(text) ? arena_push(arena, (uint64_t)length + 1, 1) : 0;
    if (copy != 0)
    {
        memcpy(copy, text, (uint64_t)length + 1);
        foreign_corpus_add(rows, (ForeignCorpusRow){ .name = copy });
    }
    else
    {
        rows->overflow = true;
    }
}

// The dynamic section's rows that the comparison reads.
static ForeignCorpusRows foreign_corpus_dynamic(const DynamicTestImage* image, Arena* arena)
{
    ForeignCorpusRows result = foreign_corpus_rows(8, arena);
    const char* needed[256] = { 0 };
    const uint32_t count = dynamic_test_needed(image, needed, BUSTER_ARRAY_LENGTH(needed));
    char line[3072] = "needed";
    uint64_t used = strlen(line);
    for (uint32_t i = 0; i < count && i < BUSTER_ARRAY_LENGTH(needed); i += 1)
    {
        used += used < sizeof(line) ? (uint64_t)snprintf(line + used, sizeof(line) - used, " %s", needed[i]) : 0;
    }
    result.overflow = result.overflow || count > BUSTER_ARRAY_LENGTH(needed) || used >= sizeof(line);
    foreign_corpus_add_text(&result, arena, "%s", line);
    uint64_t value = 0;
    const bool flags = dynamic_test_tag(image, DT_FLAGS_1, &value);
    foreign_corpus_add_text(&result, arena, "pie %d", flags && (value & DF_1_PIE) != 0);
    foreign_corpus_add_text(&result, arena, "soname %d", dynamic_test_tag(image, DT_SONAME, &value));
    foreign_corpus_add_text(&result, arena, "init %d", dynamic_test_tag(image, DT_INIT, &value));
    foreign_corpus_add_text(&result, arena, "fini %d", dynamic_test_tag(image, DT_FINI, &value));
    value = 0;
    const bool init_array = dynamic_test_tag(image, DT_INIT_ARRAY, &value);
    value = 0;
    dynamic_test_tag(image, DT_INIT_ARRAYSZ, &value);
    foreign_corpus_add_text(&result, arena, "init_array %d %" PRIu64, init_array, value);
    const bool fini_array = dynamic_test_tag(image, DT_FINI_ARRAY, &value);
    value = 0;
    dynamic_test_tag(image, DT_FINI_ARRAYSZ, &value);
    foreign_corpus_add_text(&result, arena, "fini_array %d %" PRIu64, fini_array, value);
    return result;
}

// An archive's members lie at even offsets, so an object's records are read through types that take any place.
typedef Elf64_Shdr ForeignCorpusSection __attribute__((aligned(1)));
typedef Elf64_Sym ForeignCorpusSymbol __attribute__((aligned(1)));
typedef Elf64_Rela ForeignCorpusRela __attribute__((aligned(1)));
typedef Elf64_Word ForeignCorpusWord __attribute__((aligned(1)));

// An object file's sections and symbols, for what the comparison reads of the inputs, apart from the linker's own reader.
typedef struct ForeignCorpusObject ForeignCorpusObject;
struct ForeignCorpusObject
{
    String8 file;
    const ForeignCorpusSection* sections;
    uint64_t section_count;
    const char* section_names;
    uint64_t section_names_size;
    const ForeignCorpusSymbol* symbols;
    uint64_t symbol_count;
    uint64_t first_global;
    const char* names;
    uint64_t names_size;
    const ForeignCorpusWord* extended;
    uint64_t extended_count;
};

static bool foreign_corpus_inside(String8 file, const ForeignCorpusSection* section)
{
    return section->sh_type != SHT_NOBITS && section->sh_offset <= file.length && section->sh_size <= file.length - section->sh_offset;
}

// An object file's ForeignCorpusObject, without sections if it isn't an x86-64 object.
static ForeignCorpusObject foreign_corpus_object(String8 file)
{
    ForeignCorpusObject result = { .file = file };
    Elf64_Ehdr header = { 0 };
    if (file.length >= sizeof(header))
    {
        memcpy(&header, file.pointer, sizeof(header));
    }
    const bool object = memcmp(header.e_ident, ELFMAG, SELFMAG) == 0 && header.e_ident[EI_CLASS] == ELFCLASS64 && header.e_type == ET_REL && header.e_machine == EM_X86_64 &&
                        header.e_shoff != 0 && header.e_shoff <= file.length && file.length - header.e_shoff >= sizeof(Elf64_Shdr);
    if (object)
    {
        const ForeignCorpusSection* sections = (const ForeignCorpusSection*)(const void*)(file.pointer + header.e_shoff);
        // The first section's header has the numbers that don't fit the file's header.
        const uint64_t count = header.e_shnum != 0 ? header.e_shnum : sections[0].sh_size;
        const uint64_t names = header.e_shstrndx != SHN_XINDEX ? header.e_shstrndx : sections[0].sh_link;
        const bool ready = count <= (file.length - header.e_shoff) / sizeof(Elf64_Shdr) && names < count && foreign_corpus_inside(file, &sections[names]);
        result.sections = ready ? sections : 0;
        result.section_count = ready ? count : 0;
        result.section_names = ready ? file.pointer + sections[names].sh_offset : 0;
        result.section_names_size = ready ? sections[names].sh_size : 0;
    }
    for (uint64_t s = 1; s < result.section_count; s += 1)
    {
        const ForeignCorpusSection* section = &result.sections[s];
        const bool inside = foreign_corpus_inside(file, section);
        if (inside && section->sh_type == SHT_SYMTAB && section->sh_link < result.section_count && foreign_corpus_inside(file, &result.sections[section->sh_link]))
        {
            result.symbols = (const ForeignCorpusSymbol*)(const void*)(file.pointer + section->sh_offset);
            result.symbol_count = section->sh_size / sizeof(Elf64_Sym);
            result.first_global = section->sh_info;
            result.names = file.pointer + result.sections[section->sh_link].sh_offset;
            result.names_size = result.sections[section->sh_link].sh_size;
        }
        else if (inside && section->sh_type == SHT_SYMTAB_SHNDX)
        {
            result.extended = (const ForeignCorpusWord*)(const void*)(file.pointer + section->sh_offset);
            result.extended_count = section->sh_size / sizeof(Elf64_Word);
        }
    }
    return result;
}

static const char* foreign_corpus_object_name(const ForeignCorpusObject* object, uint64_t symbol)
{
    return object->symbols[symbol].st_name < object->names_size ? object->names + object->symbols[symbol].st_name : "";
}

static const char* foreign_corpus_section_name(const ForeignCorpusObject* object, uint64_t section)
{
    return object->sections[section].sh_name < object->section_names_size ? object->section_names + object->sections[section].sh_name : "";
}

// The section that an object's symbol is defined in, or 0 for one that isn't in a section.
static uint64_t foreign_corpus_object_section(const ForeignCorpusObject* object, uint64_t symbol)
{
    const uint64_t index = object->symbols[symbol].st_shndx;
    const uint64_t section = index == SHN_XINDEX ? (symbol < object->extended_count ? object->extended[symbol] : 0) : index < SHN_LORESERVE ? index : 0;
    return section < object->section_count ? section : 0;
}

// A file's bytes, mapped, or none. foreign_corpus_unmap gives them back.
static String8 foreign_corpus_map(const char* path)
{
    String8 result = { 0 };
    struct stat status;
    const int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file >= 0 && fstat(file, &status) == 0 && S_ISREG(status.st_mode) && status.st_size > 0)
    {
        void* bytes = mmap(0, (size_t)status.st_size, PROT_READ, MAP_PRIVATE, file, 0);
        result = bytes != MAP_FAILED ? (String8){ .pointer = bytes, .length = (uint64_t)status.st_size } : result;
    }
    if (file >= 0)
    {
        close(file);
    }
    return result;
}

static void foreign_corpus_unmap(String8 file)
{
    if (file.length != 0)
    {
        munmap(file.pointer, file.length);
    }
}

// The members of an archive one after the other: `at` is where the next one's header is (8 for the first).
typedef struct ForeignCorpusMember ForeignCorpusMember;
struct ForeignCorpusMember
{
    char name[1024];
    // Empty for a thin archive's, whose file is named relative to the archive's directory.
    String8 bytes;
};

static bool foreign_corpus_next_member(String8 archive, uint64_t* at, String8* long_names, ForeignCorpusMember* member)
{
    const bool thin = archive.length >= 8 && memcmp(archive.pointer, "!<thin>\n", 8) == 0;
    bool found = false;
    bool more = archive.length >= 8 && (thin || memcmp(archive.pointer, "!<arch>\n", 8) == 0);
    while (more && !found)
    {
        more = *at <= archive.length && archive.length - *at >= 60 && memcmp(archive.pointer + *at + 58, "`\n", 2) == 0;
        if (more)
        {
            const char* header = archive.pointer + *at;
            char number[11] = { 0 };
            memcpy(number, header + 48, 10);
            const uint64_t size = strtoull(number, 0, 10);
            const bool table = memcmp(header, "//", 2) == 0;
            const bool symbols = memcmp(header, "/ ", 2) == 0 || memcmp(header, "/SYM64/", 7) == 0;
            const uint64_t stored = thin && !table && !symbols ? 0 : size;
            more = stored <= archive.length - *at - 60;
            const String8 bytes = { .pointer = archive.pointer + *at + 60, .length = more ? stored : 0 };
            if (more && table)
            {
                *long_names = bytes;
            }
            else if (more && !symbols)
            {
                const char* name = header;
                uint64_t limit = 16;
                if (header[0] == '/')
                {
                    memcpy(number, header + 1, 10);
                    const uint64_t offset = strtoull(number, 0, 10);
                    name = offset < long_names->length ? long_names->pointer + offset : header;
                    limit = offset < long_names->length ? long_names->length - offset : 0;
                }
                uint64_t length = 0;
                // A long name ends with "/\n", as a path has other slashes; a short one with its only slash.
                while (length < limit && (header[0] == '/' ? name[length] != '\n' : name[length] != '/'))
                {
                    length += 1;
                }
                length -= header[0] == '/' && length != 0 && name[length - 1] == '/' ? 1 : 0;
                snprintf(member->name, sizeof(member->name), "%.*s", (int)length, name);
                member->bytes = bytes;
                found = true;
            }
            *at += 60 + stored + (stored & 1);
        }
    }
    return found;
}

static const char* foreign_corpus_base_name(const char* path)
{
    const char* slash = strrchr(path, '/');
    return slash != 0 ? slash + 1 : path;
}

// The files that one linker loaded, from its --trace: a line "path" or "archive(member)" each, with the path resolved and
// the member's file name alone, in order. And of the line: the names that it wraps (--wrap), which change what an undefined
// name refers to (foreign_corpus_reference), whether it collects garbage (--gc-sections), whether it leaves out debug sections (-S), and
// whether an index takes the place of the sections with the names for a debugger (--gdb-index).
typedef struct ForeignCorpusLoaded ForeignCorpusLoaded;
struct ForeignCorpusLoaded
{
    char** files;
    uint64_t count;
    // Files that it may have loaded beside those, or null: nothing of them is in the output but imports that they refer to.
    char** opened;
    uint64_t opened_count;
    char** wraps;
    uint32_t wrap_count;
    bool wraps_defined;
    bool collects;
    bool drops_debug;
    bool indexes_debug;
};

static int foreign_corpus_compare_text(const void* a, const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

// Reads the trace that a linker started in `directory` (0 for the test's own) printed into the file `log`. Lines that name
// no file are something else that it printed.
static ForeignCorpusLoaded foreign_corpus_loaded(const char* log, const char* directory, Arena* arena)
{
    ForeignCorpusLoaded result = { 0 };
    const String8 text = foreign_corpus_map(log);
    uint64_t lines = 1;
    for (uint64_t i = 0; i < text.length; i += 1)
    {
        lines += text.pointer[i] == '\n' ? 1 : 0;
    }
    result.files = BUSTER_ARENA_PUSH_ARRAY(arena, char*, lines);
    char last_path[PATH_MAX] = { 0 };
    char last_resolved[PATH_MAX] = { 0 };
    for (uint64_t at = 0; result.files != 0 && at < text.length;)
    {
        const char* end = memchr(text.pointer + at, '\n', text.length - at);
        const uint64_t length = end != 0 ? (uint64_t)(end - (text.pointer + at)) : text.length - at;
        char line[2 * PATH_MAX];
        snprintf(line, sizeof(line), "%.*s", (int)(length < sizeof(line) ? length : 0), text.pointer + at);
        char* file = strncmp(line, "trace: ", 7) == 0 ? line + 7 : line;
        const uint64_t used = strlen(file);
        char* member = used != 0 && file[used - 1] == ')' ? strrchr(file, '(') : 0;
        if (member != 0)
        {
            *member = 0;
            file[used - 1] = 0;
            member += 1;
        }
        char path[PATH_MAX];
        const int written = snprintf(path, sizeof(path), "%s%s%s", directory != 0 && file[0] != '/' ? directory : "", directory != 0 && file[0] != '/' ? "/" : "", file);
        bool known = written > 0 && (uint64_t)written < sizeof(path) && strcmp(path, last_path) == 0;
        if (!known && written > 0 && (uint64_t)written < sizeof(path) && realpath(path, last_resolved) != 0)
        {
            memcpy(last_path, path, sizeof(path));
            known = true;
        }
        else if (!known)
        {
            last_path[0] = 0;
        }
        const char* name = member != 0 ? foreign_corpus_base_name(member) : "";
        const uint64_t size = strlen(last_resolved) + strlen(name) + 3;
        char* copy = known ? arena_push(arena, size, 1) : 0;
        if (copy != 0)
        {
            snprintf(copy, size, member != 0 ? "%s(%s)" : "%s%s", last_resolved, name);
            result.files[result.count] = copy;
            result.count += 1;
        }
        at += length + 1;
    }
    if (result.count != 0)
    {
        qsort(result.files, result.count, sizeof(char*), foreign_corpus_compare_text);
    }
    foreign_corpus_unmap(text);
    return result;
}

// What the files that one side alone loaded define: their names' hashes, in order, and how many 64-bit addresses their
// loaded sections hold, each at most one more relative relocation.
typedef struct ForeignCorpusEvidence ForeignCorpusEvidence;
struct ForeignCorpusEvidence
{
    uint64_t* names;
    uint64_t count;
    uint64_t capacity;
    uint64_t addresses;
    uint64_t files;
    bool overflow;
};

#define BUSTER_FOREIGN_CORPUS_EVIDENCE (1u << 22)

static void foreign_corpus_evidence_add(ForeignCorpusEvidence* evidence, String8 file)
{
    const ForeignCorpusObject object = foreign_corpus_object(file);
    evidence->files += object.section_count != 0 ? 1 : 0;
    for (uint64_t i = 1; i < object.symbol_count; i += 1)
    {
        if (object.symbols[i].st_shndx != SHN_UNDEF && object.symbols[i].st_name != 0)
        {
            evidence->overflow = evidence->overflow || evidence->count == evidence->capacity;
            if (!evidence->overflow)
            {
                evidence->names[evidence->count] = foreign_corpus_name_hash(foreign_corpus_object_name(&object, i));
                evidence->count += 1;
            }
        }
    }
    for (uint64_t s = 1; s < object.section_count; s += 1)
    {
        const ForeignCorpusSection* section = &object.sections[s];
        const bool loaded = section->sh_type == SHT_RELA && foreign_corpus_inside(file, section) && section->sh_info < object.section_count &&
                            (object.sections[section->sh_info].sh_flags & SHF_ALLOC) != 0;
        const ForeignCorpusRela* entries = (const ForeignCorpusRela*)(const void*)(file.pointer + section->sh_offset);
        for (uint64_t i = 0; loaded && i < section->sh_size / sizeof(Elf64_Rela); i += 1)
        {
            evidence->addresses += ELF64_R_TYPE(entries[i].r_info) == R_X86_64_64 ? 1 : 0;
        }
    }
}

// The evidence of the files in `loaded` that `other` hasn't.
static ForeignCorpusEvidence foreign_corpus_evidence(const ForeignCorpusLoaded* loaded, const ForeignCorpusLoaded* other, Arena* arena)
{
    ForeignCorpusEvidence result = { .names = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, BUSTER_FOREIGN_CORPUS_EVIDENCE), .capacity = BUSTER_FOREIGN_CORPUS_EVIDENCE };
    result.capacity = result.names != 0 ? result.capacity : 0;
    uint64_t j = 0;
    for (uint64_t i = 0; i < loaded->count; i += 1)
    {
        while (j < other->count && strcmp(other->files[j], loaded->files[i]) < 0)
        {
            j += 1;
        }
        const bool both = j < other->count && strcmp(other->files[j], loaded->files[i]) == 0;
        j += both ? 1 : 0;
        if (!both)
        {
            char path[PATH_MAX + 16];
            snprintf(path, sizeof(path), "%s", loaded->files[i]);
            const uint64_t length = strlen(path);
            char* member = length != 0 && path[length - 1] == ')' ? strrchr(path, '(') : 0;
            if (member != 0)
            {
                *member = 0;
                path[length - 1] = 0;
                member += 1;
            }
            const String8 file = foreign_corpus_map(path);
            if (member == 0)
            {
                foreign_corpus_evidence_add(&result, file);
            }
            ForeignCorpusMember found;
            String8 long_names = { 0 };
            uint64_t at = 8;
            while (member != 0 && foreign_corpus_next_member(file, &at, &long_names, &found))
            {
                if (strcmp(foreign_corpus_base_name(found.name), member) == 0 && found.bytes.length != 0)
                {
                    foreign_corpus_evidence_add(&result, found.bytes);
                }
                else if (strcmp(foreign_corpus_base_name(found.name), member) == 0)
                {
                    char thin[2 * PATH_MAX];
                    snprintf(thin, sizeof(thin), "%.*s%s", found.name[0] == '/' ? 0 : (int)(foreign_corpus_base_name(path) - path), path, found.name);
                    const String8 bytes = foreign_corpus_map(thin);
                    foreign_corpus_evidence_add(&result, bytes);
                    foreign_corpus_unmap(bytes);
                }
            }
            foreign_corpus_unmap(file);
        }
    }
    if (result.count != 0)
    {
        qsort(result.names, result.count, sizeof(uint64_t), foreign_corpus_compare_addresses);
    }
    return result;
}

// Calls `each` for every file in `loaded`, with its bytes and its name. An archive is read once for all its members.
static void foreign_corpus_each_file(const ForeignCorpusLoaded* loaded, void (*each)(void* context, String8 file, const char* path), void* context)
{
    for (uint64_t i = 0; i < loaded->count;)
    {
        char path[PATH_MAX + 16];
        snprintf(path, sizeof(path), "%s", loaded->files[i]);
        const uint64_t length = strlen(path);
        char* member = length != 0 && path[length - 1] == ')' ? strrchr(path, '(') : 0;
        if (member != 0)
        {
            *member = 0;
        }
        const String8 file = foreign_corpus_map(path);
        uint64_t end = i + 1;
        if (member == 0)
        {
            each(context, file, path);
        }
        else
        {
            // The members of one archive follow each other.
            const uint64_t prefix = strlen(path);
            while (end < loaded->count && strncmp(loaded->files[end], path, prefix) == 0 && loaded->files[end][prefix] == '(')
            {
                end += 1;
            }
            ForeignCorpusMember found;
            String8 long_names = { 0 };
            uint64_t at = 8;
            while (foreign_corpus_next_member(file, &at, &long_names, &found))
            {
                char wanted[PATH_MAX + 1100];
                snprintf(wanted, sizeof(wanted), "%s(%s)", path, foreign_corpus_base_name(found.name));
                char* key = wanted;
                if (bsearch(&key, loaded->files + i, end - i, sizeof(char*), foreign_corpus_compare_text) != 0)
                {
                    char thin[2 * PATH_MAX];
                    snprintf(thin, sizeof(thin), "%.*s%s", found.name[0] == '/' ? 0 : (int)(foreign_corpus_base_name(path) - path), path, found.name);
                    const String8 bytes = found.bytes.length != 0 ? found.bytes : foreign_corpus_map(thin);
                    each(context, bytes, wanted);
                    foreign_corpus_unmap(found.bytes.length != 0 ? (String8){ 0 } : bytes);
                }
            }
        }
        i = end;
        foreign_corpus_unmap(file);
    }
}

// Hashes in a table of their own, in order once they are sorted.
typedef struct ForeignCorpusHashes ForeignCorpusHashes;
struct ForeignCorpusHashes
{
    uint64_t* values;
    uint64_t count;
    uint64_t capacity;
};

static void foreign_corpus_hashes_add(ForeignCorpusHashes* hashes, uint64_t hash)
{
    if (hashes->count == hashes->capacity)
    {
        const uint64_t capacity = hashes->capacity != 0 ? hashes->capacity * 2 : 4096;
        uint64_t* grown = realloc(hashes->values, capacity * sizeof(uint64_t));
        hashes->values = grown != 0 ? grown : hashes->values;
        hashes->capacity = grown != 0 ? capacity : hashes->capacity;
    }
    if (hashes->count < hashes->capacity)
    {
        hashes->values[hashes->count] = hash;
        hashes->count += 1;
    }
}

// The COMDAT groups that several loaded files have, any of whose copies a linker may keep, and the names that these copies
// refer to and the local ones that they define: the copies may refer to one function each in its way, by its name or by its
// section, and only a reference by name may need a GOT slot; and a compiler gives a copy its own local parts
// (f.isra.0, f.constprop.0) as it sees fit in that file. And the local names in mergeable sections, whose pieces garbage
// collection may drop one by one, where a hidden name counts as local too, and those of functions' tables for unwinding (.gcc_except_table.FUNCTION), each with its
// function's name at the same place in `owners`, until foreign_corpus_copies keeps those whose function we don't have. And every
// definition of the files, by its name, type and size, which a symbol that only one linker's garbage collection keeps has to be.
typedef struct ForeignCorpusCopies ForeignCorpusCopies;
struct ForeignCorpusCopies
{
    ForeignCorpusHashes groups;
    // The definitions that several files have a copy of, by a COMDAT group's signature or a weak name, and how many files do.
    ForeignCorpusHashes twins;
    ForeignCorpusHashes twin_counts;
    ForeignCorpusHashes names;
    ForeignCorpusHashes locals;
    ForeignCorpusHashes merged;
    ForeignCorpusHashes tables;
    ForeignCorpusHashes owners;
    ForeignCorpusHashes defined;
    bool naming;
    bool read;
};

// The signature of a COMDAT group by its section, or 0 for another section.
static uint64_t foreign_corpus_group(const ForeignCorpusObject* object, String8 file, uint64_t at)
{
    const ForeignCorpusSection* section = &object->sections[at];
    const ForeignCorpusWord* words = (const ForeignCorpusWord*)(const void*)(file.pointer + section->sh_offset);
    const bool group = section->sh_type == SHT_GROUP && foreign_corpus_inside(file, section) && section->sh_size >= sizeof(Elf64_Word) && (words[0] & GRP_COMDAT) != 0 &&
                       section->sh_info < object->symbol_count;
    return group ? foreign_corpus_name_hash(foreign_corpus_object_name(object, section->sh_info)) : 0;
}

static uint64_t foreign_corpus_definition_hash(const char* name, uint8_t type, uint64_t size)
{
    return foreign_corpus_mix(foreign_corpus_mix(foreign_corpus_name_hash(name), type), size);
}

static void foreign_corpus_copies_file(void* context, String8 file, const char* path)
{
    (void)path;
    ForeignCorpusCopies* copies = context;
    const ForeignCorpusObject object = foreign_corpus_object(file);
    uint8_t* members = copies->naming && object.section_count != 0 ? calloc(object.section_count, 1) : 0;
    // A file counts once for a definition, also where a group's signature is the name of its member.
    const uint64_t twins = copies->twins.count;
    for (uint64_t i = object.first_global; !copies->naming && i < object.symbol_count; i += 1)
    {
        const bool weak = ELF64_ST_BIND(object.symbols[i].st_info) == STB_WEAK && foreign_corpus_object_section(&object, i) != 0;
        if (weak)
        {
            foreign_corpus_hashes_add(&copies->twins, foreign_corpus_name_hash(foreign_corpus_object_name(&object, i)));
        }
    }
    for (uint64_t s = 1; s < object.section_count; s += 1)
    {
        const ForeignCorpusSection* section = &object.sections[s];
        const ForeignCorpusWord* words = (const ForeignCorpusWord*)(const void*)(file.pointer + section->sh_offset);
        const uint64_t signature = foreign_corpus_group(&object, file, s);
        if (signature != 0)
        {
            if (!copies->naming)
            {
                foreign_corpus_hashes_add(&copies->groups, signature);
                foreign_corpus_hashes_add(&copies->twins, signature);
            }
            else if (members != 0 && copies->groups.count != 0 &&
                     bsearch(&signature, copies->groups.values, copies->groups.count, sizeof(uint64_t), foreign_corpus_compare_addresses) != 0)
            {
                for (uint64_t w = 1; w < section->sh_size / sizeof(Elf64_Word); w += 1)
                {
                    members[words[w] < object.section_count ? words[w] : 0] = 1;
                }
            }
        }
    }
    for (uint64_t s = 1; members != 0 && s < object.section_count; s += 1)
    {
        const ForeignCorpusSection* section = &object.sections[s];
        const ForeignCorpusRela* entries = (const ForeignCorpusRela*)(const void*)(file.pointer + section->sh_offset);
        const bool wanted = section->sh_type == SHT_RELA && foreign_corpus_inside(file, section) && section->sh_info < object.section_count && members[section->sh_info] != 0;
        for (uint64_t i = 0; wanted && i < section->sh_size / sizeof(Elf64_Rela); i += 1)
        {
            const uint64_t symbol = ELF64_R_SYM(entries[i].r_info);
            if (symbol >= object.first_global && symbol < object.symbol_count)
            {
                foreign_corpus_hashes_add(&copies->names, foreign_corpus_name_hash(foreign_corpus_object_name(&object, symbol)));
            }
        }
    }
    for (uint64_t i = 1; members != 0 && i < object.symbol_count; i += 1)
    {
        if (object.symbols[i].st_shndx != SHN_UNDEF && object.symbols[i].st_name != 0)
        {
            foreign_corpus_hashes_add(&copies->defined, foreign_corpus_definition_hash(foreign_corpus_object_name(&object, i), ELF64_ST_TYPE(object.symbols[i].st_info), object.symbols[i].st_size));
        }
        const bool local = i < object.first_global || ELF64_ST_VISIBILITY(object.symbols[i].st_other) == STV_HIDDEN || ELF64_ST_VISIBILITY(object.symbols[i].st_other) == STV_INTERNAL;
        const uint64_t section = local ? foreign_corpus_object_section(&object, i) : 0;
        if (section != 0 && members[section] != 0 && object.symbols[i].st_name != 0)
        {
            foreign_corpus_hashes_add(&copies->locals, foreign_corpus_name_hash(foreign_corpus_object_name(&object, i)));
        }
        else if (section != 0 && (object.sections[section].sh_flags & SHF_MERGE) != 0 && object.symbols[i].st_name != 0)
        {
            foreign_corpus_hashes_add(&copies->merged, foreign_corpus_name_hash(foreign_corpus_object_name(&object, i)));
        }
        else if (section != 0 && object.symbols[i].st_name != 0 && strncmp(foreign_corpus_section_name(&object, section), ".gcc_except_table.", 18) == 0)
        {
            foreign_corpus_hashes_add(&copies->tables, foreign_corpus_name_hash(foreign_corpus_object_name(&object, i)));
            foreign_corpus_hashes_add(&copies->owners, foreign_corpus_name_hash(foreign_corpus_section_name(&object, section) + 18));
        }
    }
    if (copies->twins.count > twins)
    {
        uint64_t* own = copies->twins.values + twins;
        const uint64_t count = copies->twins.count - twins;
        qsort(own, count, sizeof(uint64_t), foreign_corpus_compare_addresses);
        uint64_t kept = 1;
        for (uint64_t i = 1; i < count; i += 1)
        {
            own[kept] = own[i];
            kept += own[i] != own[kept - 1] ? 1 : 0;
        }
        copies->twins.count = twins + kept;
    }
    free(members);
}

static void foreign_corpus_hashes_sort(ForeignCorpusHashes* hashes)
{
    if (hashes->count != 0)
    {
        qsort(hashes->values, hashes->count, sizeof(uint64_t), foreign_corpus_compare_addresses);
    }
}

// Keeps each hash once that is there several times, in order, and adds how many times to `counts`, if any.
static void foreign_corpus_hashes_repeated(ForeignCorpusHashes* hashes, ForeignCorpusHashes* counts)
{
    uint64_t kept = 0;
    uint64_t end = 0;
    for (uint64_t begin = 0; begin < hashes->count; begin = end)
    {
        const uint64_t hash = hashes->values[begin];
        while (end < hashes->count && hashes->values[end] == hash)
        {
            end += 1;
        }
        if (end - begin > 1)
        {
            hashes->values[kept] = hash;
            kept += 1;
            if (counts != 0)
            {
                foreign_corpus_hashes_add(counts, end - begin);
            }
        }
    }
    hashes->count = kept;
}

static void foreign_corpus_free_copies(ForeignCorpusCopies* copies)
{
    free(copies->groups.values);
    free(copies->twins.values);
    free(copies->twin_counts.values);
    free(copies->names.values);
    free(copies->locals.values);
    free(copies->merged.values);
    free(copies->tables.values);
    free(copies->owners.values);
    free(copies->defined.values);
}

// Reads the loaded files' groups, keeps those that are there more than once, and then reads what their copies refer to.
static void foreign_corpus_read_copies(ForeignCorpusCopies* copies, const ForeignCorpusLoaded* loaded)
{
    foreign_corpus_each_file(loaded, foreign_corpus_copies_file, copies);
    foreign_corpus_hashes_sort(&copies->groups);
    foreign_corpus_hashes_sort(&copies->twins);
    foreign_corpus_hashes_repeated(&copies->groups, 0);
    foreign_corpus_hashes_repeated(&copies->twins, &copies->twin_counts);
    copies->naming = true;
    foreign_corpus_each_file(loaded, foreign_corpus_copies_file, copies);
    foreign_corpus_hashes_sort(&copies->names);
    foreign_corpus_hashes_sort(&copies->locals);
    foreign_corpus_hashes_sort(&copies->merged);
    foreign_corpus_hashes_sort(&copies->defined);
    copies->read = true;
}

// What a reference linker writes otherwise than link-foreign, where both choices are valid: the comparison counts each
// row it explains as documented, prints the counts, and fails on any other row one side has alone.
typedef enum ForeignCorpusReason
{
    FOREIGN_CORPUS_REASON_NONE,
    FOREIGN_CORPUS_REASON_WEAK_UNDEFINED,
    FOREIGN_CORPUS_REASON_GROUP_SIGNATURE,
    FOREIGN_CORPUS_REASON_FRAME_END,
    FOREIGN_CORPUS_REASON_WEAK_ALIAS,
    FOREIGN_CORPUS_REASON_INTERNAL,
    FOREIGN_CORPUS_REASON_BOUNDS,
    FOREIGN_CORPUS_REASON_SYMBOLIC_COPY,
    FOREIGN_CORPUS_REASON_SECOND_SLOT,
    FOREIGN_CORPUS_REASON_RELATIVE,
    FOREIGN_CORPUS_REASON_CANONICAL_IFUNC,
    FOREIGN_CORPUS_REASON_LINK_WARNING,
    FOREIGN_CORPUS_REASON_LOCAL_VISIBILITY,
    FOREIGN_CORPUS_REASON_IFUNC_FUNCTION,
    FOREIGN_CORPUS_REASON_UNREFERENCED_BOUNDS,
    FOREIGN_CORPUS_REASON_IFUNC_POINTER,
    FOREIGN_CORPUS_REASON_LOCAL_BINDING,
    FOREIGN_CORPUS_REASON_TEMP_LABEL,
    FOREIGN_CORPUS_REASON_DATA_START_BINDING,
    FOREIGN_CORPUS_REASON_COMDAT_COPY,
    FOREIGN_CORPUS_REASON_RELAXED_SLOT,
    FOREIGN_CORPUS_REASON_KEPT_MEMBER,
    FOREIGN_CORPUS_REASON_EXTRA_MEMBER,
    FOREIGN_CORPUS_REASON_LOCAL_REFERENCE,
    FOREIGN_CORPUS_REASON_VERSION_NAME,
    FOREIGN_CORPUS_REASON_COPY_SLOT,
    FOREIGN_CORPUS_REASON_COPY_LOCAL,
    FOREIGN_CORPUS_REASON_COPIED_SLOT,
    FOREIGN_CORPUS_REASON_MERGED_LOCAL,
    FOREIGN_CORPUS_REASON_ABSOLUTE_LOCAL,
    FOREIGN_CORPUS_REASON_DEAD_TABLE,
    FOREIGN_CORPUS_REASON_NEEDED_ORDER,
    FOREIGN_CORPUS_REASON_SCRIPTED_BOUNDS,
    FOREIGN_CORPUS_REASON_COPY_KEPT,
    FOREIGN_CORPUS_REASON_KEPT_LABEL,
    FOREIGN_CORPUS_REASON_COLLECTED,
    FOREIGN_CORPUS_REASON_WHOLE_GROUP,
    FOREIGN_CORPUS_REASONS,
} ForeignCorpusReason;

static const char* const foreign_corpus_reasons[FOREIGN_CORPUS_REASONS] = {
    [FOREIGN_CORPUS_REASON_WEAK_UNDEFINED] = "a weak undefined name that nothing defines and that has no version is left out of .dynsym, with its GOT slot's relocation",
    [FOREIGN_CORPUS_REASON_GROUP_SIGNATURE] = "a COMDAT group's signature, a local of its group section, is kept as an absolute local",
    [FOREIGN_CORPUS_REASON_FRAME_END] = "crtend's __FRAME_END__ and crtbeginT.o's __EH_FRAME_BEGIN__, locals of .eh_frame, are left out, with the .eh_frame it rebuilds",
    [FOREIGN_CORPUS_REASON_WEAK_ALIAS] = "the names a copy relocation defines are bound weakly",
    [FOREIGN_CORPUS_REASON_INTERNAL] = "a symbol of internal visibility is written as hidden",
    [FOREIGN_CORPUS_REASON_BOUNDS] = "the __start_ and __stop_ names are written local, where GNU ld and lld write them global and protected",
    [FOREIGN_CORPUS_REASON_SYMBOLIC_COPY] = "an R_X86_64_64 to a library's data, scanned before the reference that copies it, stays symbolic",
    [FOREIGN_CORPUS_REASON_SECOND_SLOT] = "a function that code both calls and loads from the GOT has two slots, .got.plt's and .got's, where link-foreign's stub reads the one",
    [FOREIGN_CORPUS_REASON_RELATIVE] = "a few GOT slots that lld and link-foreign relax keep relative relocations",
    [FOREIGN_CORPUS_REASON_CANONICAL_IFUNC] = "an IFUNC whose address is taken is written as a function of no size at its stub, where link-foreign keeps the IFUNC at its resolver",
    [FOREIGN_CORPUS_REASON_LINK_WARNING] = "the symbols of libc.a's .gnu.warning sections, which GNU ld reads for link-time warnings and link-foreign leaves out with them, are kept",
    [FOREIGN_CORPUS_REASON_LOCAL_VISIBILITY] = "a symbol that hidden visibility or a version script makes local is written with default visibility, where link-foreign writes a hidden one",
    [FOREIGN_CORPUS_REASON_IFUNC_FUNCTION] = "in a static executable, an IFUNC is written as a function at its stub",
    [FOREIGN_CORPUS_REASON_UNREFERENCED_BOUNDS] = "the __start_ and __stop_ names of every section named as a C identifier are defined, local, though nothing refers to them",
    [FOREIGN_CORPUS_REASON_LOCAL_BINDING] = "mold localizes non-exported executable symbols in its regular symbol table",
    [FOREIGN_CORPUS_REASON_TEMP_LABEL] = "mold retains temporary local labels omitted by link-foreign",
    [FOREIGN_CORPUS_REASON_DATA_START_BINDING] = "data_start is written global at the .data section's start, where GNU ld and lld keep Scrt1.o's weak definition bound weak",
    [FOREIGN_CORPUS_REASON_IFUNC_POINTER] = "a pointer to an IFUNC outside the GOT gets an IRELATIVE relocation, the IFUNC's address, where link-foreign and lld relocate it relative to the IFUNC's stub",
    [FOREIGN_CORPUS_REASON_COMDAT_COPY] = "a weak definition whose copies in the inputs differ in size is kept from another input than the reference linker keeps it from",
    [FOREIGN_CORPUS_REASON_RELAXED_SLOT] = "a GOT slot for a name that the output defines and nothing can replace is kept, where lld relaxes the load to the definition's address",
    [FOREIGN_CORPUS_REASON_KEPT_MEMBER] = "a definition of a file that the reference linker alone loads, for a name that another loaded file defines too",
    [FOREIGN_CORPUS_REASON_EXTRA_MEMBER] = "a definition of a file that link-foreign alone loads, for a name that another loaded file defines too",
    [FOREIGN_CORPUS_REASON_LOCAL_REFERENCE] = "a reference to a vague-linkage definition is bound locally, where the reference linker keeps it symbolic",
    [FOREIGN_CORPUS_REASON_COPY_SLOT] = "a GOT slot is only for a reference in a COMDAT group that several files have, of which each linker keeps another's",
    [FOREIGN_CORPUS_REASON_COPY_LOCAL] = "a local symbol is of a COMDAT group that several files have, of which each linker keeps another's copy",
    [FOREIGN_CORPUS_REASON_COPIED_SLOT] = "a GOT slot for a library's data that the output copies is bound by name, where link-foreign's code reaches the copy itself",
    [FOREIGN_CORPUS_REASON_MERGED_LOCAL] = "a local symbol in a mergeable section is left out where garbage collection drops its piece, whose name link-foreign keeps",
    [FOREIGN_CORPUS_REASON_ABSOLUTE_LOCAL] = "an absolute local symbol, such as an assembler's constant, is kept, which link-foreign leaves out",
    [FOREIGN_CORPUS_REASON_DEAD_TABLE] = "the table for unwinding of a function that garbage collection dropped is kept, which link-foreign drops too",
    [FOREIGN_CORPUS_REASON_NEEDED_ORDER] = "the needed libraries are in the order of their first mention, where link-foreign has one that --as-needed takes at a later mention there, as GNU ld does",
    [FOREIGN_CORPUS_REASON_SCRIPTED_BOUNDS] = "the __start_ and __stop_ names that a version script makes local are exported, where GNU ld, mold and link-foreign write them local",
    [FOREIGN_CORPUS_REASON_COPY_KEPT] = "garbage collection keeps what one copy of a COMDAT group or a weak definition refers to or has, and another copy, which the other linker may keep, doesn't",
    [FOREIGN_CORPUS_REASON_WHOLE_GROUP] = "garbage collection keeps a COMDAT group as a whole, with what that reaches, where link-foreign keeps each of its sections by itself",
    [FOREIGN_CORPUS_REASON_KEPT_LABEL] = "a temporary label (.L) that an object's symbol table has is kept, where link-foreign drops them all",
    [FOREIGN_CORPUS_REASON_COLLECTED] = "garbage collection keeps other definitions of the files, at most one in 10,000: each linker keeps its own copy of a COMDAT group or a weak definition, and what only that one reaches",
    [FOREIGN_CORPUS_REASON_VERSION_NAME] = "each version that the output defines is an absolute symbol of its name too, as in GNU ld's",
};

typedef struct ForeignCorpusContext ForeignCorpusContext;
struct ForeignCorpusContext
{
    const char* linker;
    bool mold;
    bool lld;
    // Whether its garbage collection keeps a COMDAT group as a whole, as GNU ld's and lld's do.
    bool whole_groups;
    // Whether the rows that one side has alone aren't printed, as where a fault was planted.
    bool quiet;
    const DynamicTestImage* ours;
    const DynamicTestImage* theirs;
    // What the files define that link-foreign alone loaded, and those that the reference linker alone did.
    ForeignCorpusEvidence extra;
    ForeignCorpusEvidence kept;
    // The files that link-foreign loaded, and what the copies of their COMDAT groups refer to, which is read on the first
    // row that asks.
    const ForeignCorpusLoaded* loaded;
    ForeignCorpusCopies copies;
    // Our image's versions, and the hashes of the names that it defines at a COPY relocation's address, a copy and its
    // aliases.
    ForeignCorpusVersions versions;
    uint64_t* copied;
    uint64_t copied_count;
    uint64_t documented[FOREIGN_CORPUS_REASONS];
    // The relative relocations: ours, and what the reference's count and the documented rows make of them.
    uint64_t relative;
    uint64_t expected;
};

static bool foreign_corpus_is_among(const uint64_t* hashes, uint64_t count, uint64_t hash)
{
    return count != 0 && bsearch(&hash, hashes, count, sizeof(uint64_t), foreign_corpus_compare_addresses) != 0;
}

// Keeps the functions' tables whose function isn't among `image`'s symbols. One that the other output has alone is a row of
// its own, so neither has the function where only its table's name is left.
static void foreign_corpus_dead_tables(ForeignCorpusCopies* copies, const DynamicTestImage* image)
{
    ForeignCorpusHashes present = { 0 };
    const ForeignCorpusTable table = foreign_corpus_table(image, ".symtab");
    for (uint64_t i = 1; copies->tables.count != 0 && i < table.count; i += 1)
    {
        foreign_corpus_hashes_add(&present, foreign_corpus_name_hash(foreign_corpus_symbol_name(image, &table, i)));
    }
    foreign_corpus_hashes_sort(&present);
    uint64_t kept = 0;
    for (uint64_t i = 0; copies->tables.count == copies->owners.count && i < copies->tables.count; i += 1)
    {
        if (!foreign_corpus_is_among(present.values, present.count, copies->owners.values[i]))
        {
            copies->tables.values[kept] = copies->tables.values[i];
            kept += 1;
        }
    }
    copies->tables.count = kept;
    foreign_corpus_hashes_sort(&copies->tables);
    free(present.values);
}

// What the copies of the loaded files' COMDAT groups refer to and define, read on the first call.
static const ForeignCorpusCopies* foreign_corpus_copies(ForeignCorpusContext* context)
{
    if (!context->copies.read && context->loaded != 0)
    {
        foreign_corpus_read_copies(&context->copies, context->loaded);
        foreign_corpus_dead_tables(&context->copies, context->ours);
    }
    return &context->copies;
}

#include <buster/compiler/foreign_corpus_reach_test.c>

// Whether two lists of words separated by spaces have the same words, each once, in any order.
static bool foreign_corpus_same_words(const char* a, const char* b)
{
    bool result = strlen(a) == strlen(b);
    while (result && a[0] != 0)
    {
        const size_t length = strcspn(a, " ");
        bool found = false;
        for (const char* at = b; !found && at[0] != 0; at += strcspn(at, " "), at += at[0] != 0 ? 1 : 0)
        {
            found = strcspn(at, " ") == length && memcmp(at, a, length) == 0;
        }
        result = found;
        a += length;
        a += a[0] != 0 ? 1 : 0;
    }
    return result;
}

// Whether one of an output's own versions has a name.
static bool foreign_corpus_defines_version(const ForeignCorpusVersions* versions, const char* name)
{
    bool result = false;
    for (uint32_t v = 0; !result && v < versions->count; v += 1)
    {
        result = versions->versions[v].name[0] != 0 && versions->versions[v].library[0] == 0 && strcmp(versions->versions[v].name, name) == 0;
    }
    return result;
}

// Whether an image's symbol table has a local symbol of a name.
static bool foreign_corpus_has_local(const DynamicTestImage* image, const char* name)
{
    const ForeignCorpusTable table = foreign_corpus_table(image, ".symtab");
    bool result = false;
    for (uint64_t i = 1; !result && i < table.count; i += 1)
    {
        result = ELF64_ST_BIND(table.symbols[i].st_info) == STB_LOCAL && strcmp(foreign_corpus_symbol_name(image, &table, i), name) == 0;
    }
    return result;
}

// An image's own definition of a dynamic symbol, 0 for none, and whether another module's can replace it at run time.
static const Elf64_Sym* foreign_corpus_definition(const DynamicTestImage* image, const char* name, bool* replaceable)
{
    const ForeignCorpusTable table = foreign_corpus_table(image, ".dynsym");
    const Elf64_Sym* result = 0;
    for (uint64_t i = 1; result == 0 && i < table.count; i += 1)
    {
        result = table.symbols[i].st_shndx != SHN_UNDEF && strcmp(foreign_corpus_symbol_name(image, &table, i), name) == 0 ? &table.symbols[i] : 0;
    }
    uint64_t flags = 0;
    uint64_t flags_1 = 0;
    uint64_t symbolic = 0;
    dynamic_test_tag(image, DT_FLAGS, &flags);
    dynamic_test_tag(image, DT_FLAGS_1, &flags_1);
    const bool bound = dynamic_test_tag(image, DT_SYMBOLIC, &symbolic) || (flags & DF_SYMBOLIC) != 0 || (flags_1 & DF_1_PIE) != 0 || image->header->e_type == ET_EXEC;
    *replaceable = result == 0 || (!bound && ELF64_ST_VISIBILITY(result->st_other) == STV_DEFAULT);
    return result;
}

// The fields that two rows of one name may differ in, for foreign_corpus_alike.
#define BUSTER_FOREIGN_CORPUS_BINDING 0x01
#define BUSTER_FOREIGN_CORPUS_TYPE 0x02
#define BUSTER_FOREIGN_CORPUS_VISIBILITY 0x04
#define BUSTER_FOREIGN_CORPUS_SIZE 0x08

static bool foreign_corpus_alike(const ForeignCorpusRow* a, const ForeignCorpusRow* b, uint32_t but)
{
    return (a->binding == b->binding || (but & BUSTER_FOREIGN_CORPUS_BINDING) != 0) && (a->type == b->type || (but & BUSTER_FOREIGN_CORPUS_TYPE) != 0) &&
           (a->visibility == b->visibility || (but & BUSTER_FOREIGN_CORPUS_VISIBILITY) != 0) && (a->size == b->size || (but & BUSTER_FOREIGN_CORPUS_SIZE) != 0) &&
           a->place == b->place;
}

// The reason why `ours` and `theirs`, rows of .symtab of one name that each side has alone, are one symbol that the
// reference linker writes its own way.
static ForeignCorpusReason foreign_corpus_pair_reason(const ForeignCorpusContext* context, const ForeignCorpusRow* ours, const ForeignCorpusRow* theirs)
{
    ForeignCorpusReason result = FOREIGN_CORPUS_REASON_NONE;
    const bool bound_name = strncmp(ours->name, "__start_", 8) == 0 || strncmp(ours->name, "__stop_", 7) == 0;
    const bool ifunc = ours->type == STT_GNU_IFUNC && theirs->type == STT_FUNC;
    const bool localized = context->mold && ours->binding != STB_LOCAL && theirs->binding == STB_LOCAL;
    const bool localized_name = ours->binding == STB_LOCAL && (ours->visibility == STV_HIDDEN || ours->visibility == STV_INTERNAL) && theirs->visibility == STV_DEFAULT;
    if (localized_name && foreign_corpus_alike(ours, theirs, BUSTER_FOREIGN_CORPUS_VISIBILITY))
    {
        result = FOREIGN_CORPUS_REASON_LOCAL_VISIBILITY;
    }
    else if (ours->type == STT_FUNC && (ours->binding == STB_LOCAL || ours->binding == STB_WEAK) &&
             foreign_corpus_alike(ours, theirs, BUSTER_FOREIGN_CORPUS_SIZE | (localized_name ? BUSTER_FOREIGN_CORPUS_VISIBILITY : 0u)))
    {
        result = FOREIGN_CORPUS_REASON_COMDAT_COPY;
    }
    else if (context->lld && ifunc && theirs->size == 0 && foreign_corpus_alike(ours, theirs, BUSTER_FOREIGN_CORPUS_TYPE | BUSTER_FOREIGN_CORPUS_SIZE))
    {
        result = FOREIGN_CORPUS_REASON_CANONICAL_IFUNC;
    }
    else if (strcmp(ours->name, "data_start") == 0 && ours->binding == STB_GLOBAL && theirs->binding == STB_WEAK &&
             foreign_corpus_alike(ours, theirs, BUSTER_FOREIGN_CORPUS_BINDING))
    {
        result = FOREIGN_CORPUS_REASON_DATA_START_BINDING;
    }
    else if (context->mold && ifunc && foreign_corpus_alike(ours, theirs, BUSTER_FOREIGN_CORPUS_TYPE))
    {
        result = FOREIGN_CORPUS_REASON_IFUNC_FUNCTION;
    }
    else if (localized && bound_name)
    {
        result = FOREIGN_CORPUS_REASON_BOUNDS;
    }
    else if (context->lld && bound_name && ours->binding == STB_LOCAL && theirs->binding == STB_GLOBAL &&
             foreign_corpus_alike(ours, theirs, BUSTER_FOREIGN_CORPUS_BINDING | BUSTER_FOREIGN_CORPUS_VISIBILITY))
    {
        result = FOREIGN_CORPUS_REASON_SCRIPTED_BOUNDS;
    }
    else if (localized && foreign_corpus_alike(ours, theirs, BUSTER_FOREIGN_CORPUS_BINDING | (ifunc ? BUSTER_FOREIGN_CORPUS_TYPE : 0u)))
    {
        // Older mold localizes non-exported executable IFUNCs and names their stubs as functions: both changes can apply
        // to one row.
        result = FOREIGN_CORPUS_REASON_LOCAL_BINDING;
    }
    else if (context->mold && foreign_corpus_alike(ours, theirs, BUSTER_FOREIGN_CORPUS_BINDING) &&
             foreign_corpus_is_among(context->copied, context->copied_count, foreign_corpus_name_hash(ours->name)))
    {
        result = FOREIGN_CORPUS_REASON_WEAK_ALIAS;
    }
    else if (context->mold && ours->visibility == STV_INTERNAL && theirs->visibility == STV_HIDDEN && foreign_corpus_alike(ours, theirs, BUSTER_FOREIGN_CORPUS_VISIBILITY))
    {
        result = FOREIGN_CORPUS_REASON_INTERNAL;
    }
    return result;
}

// The reason a row that one side has alone (ours, or the reference's) is the reference linker's documented choice.
static ForeignCorpusReason foreign_corpus_reason(ForeignCorpusContext* context, ForeignCorpusCategory category, bool ours, const ForeignCorpusRow* row,
                                                 const ForeignCorpusRows* other)
{
    ForeignCorpusReason result = FOREIGN_CORPUS_REASON_NONE;
    const uint64_t first = foreign_corpus_first_named(other, row->name);
    const bool paired = first < other->left_count && strcmp(other->left[first]->name, row->name) == 0;
    const uint64_t name = foreign_corpus_name_hash(row->name);
    if (category == FOREIGN_CORPUS_SYMBOLS)
    {
        for (uint64_t i = first; result == FOREIGN_CORPUS_REASON_NONE && i < other->left_count && strcmp(other->left[i]->name, row->name) == 0; i += 1)
        {
            result = foreign_corpus_pair_reason(context, ours ? row : other->left[i], ours ? other->left[i] : row);
        }
        const bool local = context->mold && !ours && row->binding == STB_LOCAL;
        const bool bound_name = strncmp(row->name, "__start_", 8) == 0 || strncmp(row->name, "__stop_", 7) == 0;
        const bool frame_label = strcmp(row->name, "__FRAME_END__") == 0 || strcmp(row->name, "__EH_FRAME_BEGIN__") == 0;
        const ForeignCorpusEvidence* evidence = ours ? &context->extra : &context->kept;
        result = result != FOREIGN_CORPUS_REASON_NONE                                                                       ? result :
                 ours && row->place == FOREIGN_CORPUS_ABSOLUTE && foreign_corpus_defines_version(&context->versions, row->name) ? FOREIGN_CORPUS_REASON_VERSION_NAME :
                 !ours && strncmp(row->name, "__evoke_link_warning_", 21) == 0                                             ? FOREIGN_CORPUS_REASON_LINK_WARNING :
                 local && row->type == STT_NOTYPE && row->size == 0 && row->visibility == STV_DEFAULT && row->place == FOREIGN_CORPUS_ABSOLUTE ?
                                                                                                                             FOREIGN_CORPUS_REASON_GROUP_SIGNATURE :
                 local && !paired && strncmp(row->name, ".L", 2) == 0                                                         ? FOREIGN_CORPUS_REASON_TEMP_LABEL :
                 local && !paired && bound_name                                                                               ? FOREIGN_CORPUS_REASON_UNREFERENCED_BOUNDS :
                 context->mold && ours && frame_label                                                                         ? FOREIGN_CORPUS_REASON_FRAME_END :
                 row->place == FOREIGN_CORPUS_DEFINED && foreign_corpus_is_among(evidence->names, evidence->count, name) ?
                                                                 (ours ? FOREIGN_CORPUS_REASON_EXTRA_MEMBER : FOREIGN_CORPUS_REASON_KEPT_MEMBER) :
                                                                 FOREIGN_CORPUS_REASON_NONE;
        if (result == FOREIGN_CORPUS_REASON_NONE && row->binding == STB_LOCAL && row->place == FOREIGN_CORPUS_DEFINED)
        {
            const ForeignCorpusHashes* locals = &foreign_corpus_copies(context)->locals;
            const bool label = context->lld && !ours && strncmp(row->name, ".L", 2) == 0;
            const ForeignCorpusHashes* merged = &context->copies.merged;
            const ForeignCorpusHashes* tables = &context->copies.tables;
            result = label                                                                ? FOREIGN_CORPUS_REASON_KEPT_LABEL :
                     foreign_corpus_is_among(locals->values, locals->count, name)         ? FOREIGN_CORPUS_REASON_COPY_LOCAL :
                     ours && foreign_corpus_is_among(merged->values, merged->count, name) ? FOREIGN_CORPUS_REASON_MERGED_LOCAL :
                     !ours && foreign_corpus_is_among(tables->values, tables->count, name) ? FOREIGN_CORPUS_REASON_DEAD_TABLE :
                                                                                              result;
        }
        else if (result == FOREIGN_CORPUS_REASON_NONE && !ours && row->binding == STB_LOCAL && row->type == STT_NOTYPE && row->place == FOREIGN_CORPUS_ABSOLUTE)
        {
            result = FOREIGN_CORPUS_REASON_ABSOLUTE_LOCAL;
        }
        if (result == FOREIGN_CORPUS_REASON_NONE && !paired && row->place == FOREIGN_CORPUS_DEFINED)
        {
            // Only what a loaded file defines so can be kept or collected, and foreign_corpus_prove_collected looks why.
            const ForeignCorpusHashes* defined = &foreign_corpus_copies(context)->defined;
            const bool known = foreign_corpus_is_among(defined->values, defined->count, foreign_corpus_definition_hash(row->name, row->type, row->size));
            result = known && context->loaded != 0 && context->loaded->collects ? FOREIGN_CORPUS_REASON_COLLECTED : result;
        }
    }
    else if (category == FOREIGN_CORPUS_VERSIONS && !ours && context->lld && (strncmp(row->name, "__start_", 8) == 0 || strncmp(row->name, "__stop_", 7) == 0) &&
             foreign_corpus_has_local(context->ours, row->name))
    {
        result = FOREIGN_CORPUS_REASON_SCRIPTED_BOUNDS;
    }
    else if (category == FOREIGN_CORPUS_DYNAMIC && (context->lld || context->mold) && strncmp(row->name, "needed ", 7) == 0)
    {
        for (uint64_t i = 0; result == FOREIGN_CORPUS_REASON_NONE && i < other->left_count; i += 1)
        {
            result = foreign_corpus_same_words(row->name, other->left[i]->name) ? FOREIGN_CORPUS_REASON_NEEDED_ORDER : result;
        }
    }
    else if (category == FOREIGN_CORPUS_VERSIONS && ours && strcmp(row->name, row->version) == 0 && foreign_corpus_defines_version(&context->versions, row->name))
    {
        result = FOREIGN_CORPUS_REASON_VERSION_NAME;
    }
    else if (category == FOREIGN_CORPUS_RELOCATIONS)
    {
        bool replaceable = true;
        const Elf64_Sym* definition = foreign_corpus_definition(context->ours, row->name, &replaceable);
        const bool vague = definition != 0 && (ELF64_ST_BIND(definition->st_info) == STB_WEAK || ELF64_ST_BIND(definition->st_info) == STB_GNU_UNIQUE);
        const bool both = foreign_corpus_has_row(other, row->hash);
        const bool absolute = !ours && row->type == FOREIGN_CORPUS_CLASS_ABSOLUTE;
        const bool slot = row->type == FOREIGN_CORPUS_CLASS_SLOT;
        result = absolute && context->lld && both && vague                                       ? FOREIGN_CORPUS_REASON_LOCAL_REFERENCE :
                 absolute && foreign_corpus_is_among(context->copied, context->copied_count, name) ? FOREIGN_CORPUS_REASON_SYMBOLIC_COPY :
                 ours && slot && context->lld && definition != 0 && !replaceable                   ? FOREIGN_CORPUS_REASON_RELAXED_SLOT :
                 !ours && slot && both                                                             ? FOREIGN_CORPUS_REASON_SECOND_SLOT :
                 !ours && slot && foreign_corpus_is_among(context->copied, context->copied_count, name) ? FOREIGN_CORPUS_REASON_COPIED_SLOT :
                                                                                                     FOREIGN_CORPUS_REASON_NONE;
        if (result == FOREIGN_CORPUS_REASON_NONE && slot && !both)
        {
            const ForeignCorpusHashes* names = &foreign_corpus_copies(context)->names;
            result = foreign_corpus_is_among(names->values, names->count, name) ? FOREIGN_CORPUS_REASON_COPY_SLOT : result;
        }
    }
    return result;
}

static void foreign_corpus_print(const ForeignCorpusRow* row, ForeignCorpusCategory category, const char* owner)
{
    static const char* const what[] = { "symbol", "dynamic", "version", "relocation" };
    printf("    %s only in %s's: %s", what[category], owner, row->name);
    if (category == FOREIGN_CORPUS_SYMBOLS)
    {
        printf(", binding %u, type %u, visibility %u, size %" PRIu64 ", %s", row->binding, row->type, row->visibility, row->size, foreign_corpus_places[row->place]);
    }
    else if (category == FOREIGN_CORPUS_VERSIONS)
    {
        printf("@%s, %s%s%s", row->version, foreign_corpus_places[row->place], row->library[0] != 0 ? ", from " : "", row->library);
    }
    else if (category == FOREIGN_CORPUS_RELOCATIONS)
    {
        printf(", %s%s%s", foreign_corpus_classes[row->type], row->place != 0 ? " " : "", row->place != 0 ? foreign_corpus_places[row->place] : "");
    }
    printf("\n");
}

// How many of `count` symbols or relocations may be on one side alone where garbage collection ran. What each linker keeps
// depends on its copies of the COMDAT groups, over any number of steps. A section that is dropped and still needed shows in
// the contents check, so this bounds how much one keeps for nothing.
static uint64_t foreign_corpus_collected(const ForeignCorpusContext* context, uint64_t count)
{
    return context->loaded != 0 && context->loaded->collects ? count / 10000 : 0;
}

// Which of the rows that one side has alone, `rows`, garbage collection explains: those of `reasons` that are COLLECTED need a chain
// (foreign_corpus_reached). One that a copy itself refers to or has is COPY_KEPT, one with a chain to a group that is kept as a whole is
// WHOLE_GROUP, and one without a chain has no reason.
static void foreign_corpus_prove_collected(ForeignCorpusContext* context, bool our_side, const ForeignCorpusRows* rows, const ForeignCorpusRows* other, ForeignCorpusReason* reasons, Arena* arena)
{
    const uint64_t mark = arena->length;
    uint64_t* alone = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, rows->left_count + 1);
    uint64_t* asked = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, rows->left_count + 1);
    ForeignCorpusChain* chains = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusChain, rows->left_count + 1);
    uint64_t alone_count = 0;
    uint32_t count = 0;
    const bool ready = alone != 0 && asked != 0 && chains != 0;
    for (uint64_t k = 0; ready && k < rows->left_count; k += 1)
    {
        const char* name = rows->left[k]->name;
        const uint64_t first = foreign_corpus_first_named(other, name);
        const bool paired = first < other->left_count && strcmp(other->left[first]->name, name) == 0;
        if (!paired)
        {
            alone[alone_count] = foreign_corpus_name_hash(name);
            alone_count += 1;
        }
        if (reasons[k] == FOREIGN_CORPUS_REASON_COLLECTED)
        {
            asked[count] = foreign_corpus_name_hash(name);
            count += 1;
        }
    }
    if (count != 0)
    {
        qsort(alone, alone_count, sizeof(uint64_t), foreign_corpus_compare_addresses);
        foreign_corpus_reached(&context->copies, context->loaded, our_side ? context->ours : context->theirs, !our_side && context->whole_groups, asked, chains, count, alone, alone_count, arena);
    }
    uint32_t at = 0;
    for (uint64_t k = 0; k < rows->left_count; k += 1)
    {
        if (reasons[k] == FOREIGN_CORPUS_REASON_COLLECTED)
        {
            const ForeignCorpusChain chain = ready ? chains[at] : (ForeignCorpusChain){ 0 };
            reasons[k] = chain.step == 0 ? FOREIGN_CORPUS_REASON_NONE :
                         chain.whole     ? FOREIGN_CORPUS_REASON_WHOLE_GROUP :
                         chain.step == 1 ? FOREIGN_CORPUS_REASON_COPY_KEPT :
                                           FOREIGN_CORPUS_REASON_COLLECTED;
            at += 1;
        }
    }
    arena_pop_to(arena, mark);
}

// Whether two sides' rows are equal as multisets, but for the rows foreign_corpus_reason explains, which it counts; up to
// 12 of the others are printed.
static bool foreign_corpus_sides_match(ForeignCorpusRows* ours, ForeignCorpusRows* theirs, ForeignCorpusCategory category, ForeignCorpusContext* context, Arena* arena)
{
    bool same = foreign_corpus_match(ours, theirs, arena);
    uint32_t printed = 0;
    for (uint32_t side = 0; same && side < 2; side += 1)
    {
        const bool our_side = side == 0;
        const ForeignCorpusRows* rows = our_side ? ours : theirs;
        const uint64_t mark = arena->length;
        ForeignCorpusReason* reasons = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusReason, rows->left_count + 1);
        same = reasons != 0;
        for (uint64_t k = 0; same && k < rows->left_count; k += 1)
        {
            reasons[k] = foreign_corpus_reason(context, category, our_side, rows->left[k], our_side ? theirs : ours);
        }
        if (same && category == FOREIGN_CORPUS_SYMBOLS)
        {
            foreign_corpus_prove_collected(context, our_side, rows, our_side ? theirs : ours, reasons, arena);
        }
        for (uint64_t k = 0; same && k < rows->left_count; k += 1)
        {
            const ForeignCorpusReason reason = reasons[k];
            context->documented[reason] += 1;
            if (reason == FOREIGN_CORPUS_REASON_NONE && printed < 12 && !context->quiet)
            {
                foreign_corpus_print(rows->left[k], category, our_side ? "link-foreign" : context->linker);
                printed += 1;
            }
        }
        arena_pop_to(arena, mark);
    }
    const bool bounded = category != FOREIGN_CORPUS_SYMBOLS || context->documented[FOREIGN_CORPUS_REASON_COLLECTED] + context->documented[FOREIGN_CORPUS_REASON_WHOLE_GROUP] <= foreign_corpus_collected(context, ours->count);
    same = same && context->documented[FOREIGN_CORPUS_REASON_NONE] == 0 && bounded;
    context->documented[FOREIGN_CORPUS_REASON_NONE] = 0;
    return same;
}

// The hashes of the names an image defines at a COPY relocation's address, into the context.
static void foreign_corpus_copied(ForeignCorpusContext* context, Arena* arena)
{
    const DynamicTestImage* image = context->ours;
    const ForeignCorpusTable table = foreign_corpus_table(image, ".dynsym");
    const Elf64_Shdr* section = dynamic_test_section(image, ".rela.dyn");
    const Elf64_Rela* entries = (const Elf64_Rela*)dynamic_test_bytes(image, section);
    const uint64_t count = entries != 0 ? section->sh_size / sizeof(Elf64_Rela) : 0;
    uint64_t* places = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, count + 1);
    context->copied = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, table.count + 1);
    uint64_t copies = 0;
    for (uint64_t r = 0; places != 0 && r < count; r += 1)
    {
        places[copies] = entries[r].r_offset;
        copies += ELF64_R_TYPE(entries[r].r_info) == R_X86_64_COPY ? 1 : 0;
    }
    if (copies != 0)
    {
        qsort(places, copies, sizeof(uint64_t), foreign_corpus_compare_addresses);
    }
    for (uint64_t i = 1; copies != 0 && context->copied != 0 && i < table.count; i += 1)
    {
        if (table.symbols[i].st_shndx != SHN_UNDEF && foreign_corpus_is_among(places, copies, table.symbols[i].st_value))
        {
            context->copied[context->copied_count] = foreign_corpus_name_hash(foreign_corpus_symbol_name(image, &table, i));
            context->copied_count += 1;
        }
    }
    if (context->copied_count != 0)
    {
        qsort(context->copied, context->copied_count, sizeof(uint64_t), foreign_corpus_compare_addresses);
    }
}

// What of an output differs from the reference linker's, a bit for each.
#define BUSTER_FOREIGN_CORPUS_DIFFERS_SYMBOLS 0x01u
#define BUSTER_FOREIGN_CORPUS_DIFFERS_DYNAMIC 0x02u
#define BUSTER_FOREIGN_CORPUS_DIFFERS_VERSIONS 0x04u
#define BUSTER_FOREIGN_CORPUS_DIFFERS_DISTINCT 0x08u
#define BUSTER_FOREIGN_CORPUS_DIFFERS_RELOCATIONS 0x10u
#define BUSTER_FOREIGN_CORPUS_DIFFERS_RELATIVE 0x20u

// Compares the context's two images: BUSTER_FOREIGN_CORPUS_DIFFERS_* for what differs otherwise than documented.
static uint32_t foreign_corpus_judge(ForeignCorpusContext* context, Arena* arena)
{
    const DynamicTestImage* ours = context->ours;
    const DynamicTestImage* theirs = context->theirs;
    uint32_t result = 0;
    context->versions = foreign_corpus_versions(ours, arena);
    foreign_corpus_copied(context, arena);
    const ForeignCorpusVersions their_versions = foreign_corpus_versions(theirs, arena);
    const uint64_t mark = arena->length;
    {
        ForeignCorpusRows our_rows = foreign_corpus_symbols(ours, arena);
        ForeignCorpusRows their_rows = foreign_corpus_symbols(theirs, arena);
        result |= foreign_corpus_sides_match(&our_rows, &their_rows, FOREIGN_CORPUS_SYMBOLS, context, arena) ? 0 : BUSTER_FOREIGN_CORPUS_DIFFERS_SYMBOLS;
        arena_pop_to(arena, mark);
    }
    {
        ForeignCorpusRows our_rows = foreign_corpus_dynamic(ours, arena);
        ForeignCorpusRows their_rows = foreign_corpus_dynamic(theirs, arena);
        result |= foreign_corpus_sides_match(&our_rows, &their_rows, FOREIGN_CORPUS_DYNAMIC, context, arena) ? 0 : BUSTER_FOREIGN_CORPUS_DIFFERS_DYNAMIC;
        arena_pop_to(arena, mark);
    }
    {
        uint64_t our_weak = 0;
        uint64_t their_weak = 0;
        ForeignCorpusRows our_rows = foreign_corpus_dynamic_symbols(ours, &context->versions, &our_weak, arena);
        ForeignCorpusRows their_rows = foreign_corpus_dynamic_symbols(theirs, &their_versions, &their_weak, arena);
        context->documented[FOREIGN_CORPUS_REASON_WEAK_UNDEFINED] += our_weak > their_weak ? our_weak - their_weak : their_weak - our_weak;
        result |= foreign_corpus_sides_match(&our_rows, &their_rows, FOREIGN_CORPUS_VERSIONS, context, arena) ? 0 : BUSTER_FOREIGN_CORPUS_DIFFERS_VERSIONS;
        arena_pop_to(arena, mark);
    }
    {
        const ForeignCorpusResolvers our_resolvers = foreign_corpus_resolvers(ours, arena);
        const ForeignCorpusResolvers their_resolvers = foreign_corpus_resolvers(theirs, arena);
        result |= foreign_corpus_distinct(&our_resolvers) && foreign_corpus_distinct(&their_resolvers) ? 0 : BUSTER_FOREIGN_CORPUS_DIFFERS_DISTINCT;
        uint64_t our_entries = 0;
        uint64_t their_entries = 0;
        context->relative = foreign_corpus_relative(ours, &our_entries);
        const uint64_t their_relative = foreign_corpus_relative(theirs, &their_entries);
        ForeignCorpusRows our_rows = foreign_corpus_relocations(ours, &context->versions, &our_resolvers, &their_resolvers, context->mold, our_entries, arena);
        ForeignCorpusRows their_rows = foreign_corpus_relocations(theirs, &their_versions, &their_resolvers, &our_resolvers, context->mold, their_entries, arena);
        // mold writes a pointer to an IFUNC outside the GOT with an IRELATIVE relocation of its own, where link-foreign
        // relocates it relative to the IFUNC's stub: each of mold's such rows is one of link-foreign's stub pointers, one
        // for one, and any either side has over is a row it has alone.
        const uint64_t before = our_rows.count;
        if (context->mold)
        {
            foreign_corpus_stub_pointers(ours, &our_resolvers, &their_resolvers, arena, &our_rows);
        }
        const uint64_t symbolic_copies = context->documented[FOREIGN_CORPUS_REASON_SYMBOLIC_COPY];
        const uint64_t local_references = context->documented[FOREIGN_CORPUS_REASON_LOCAL_REFERENCE];
        context->documented[FOREIGN_CORPUS_REASON_IFUNC_POINTER] += our_rows.count - before;
        result |= foreign_corpus_sides_match(&our_rows, &their_rows, FOREIGN_CORPUS_RELOCATIONS, context, arena) ? 0 : BUSTER_FOREIGN_CORPUS_DIFFERS_RELOCATIONS;
        // A symbolic R_X86_64_64 to a copy is a relative one in link-foreign's file, and so is a pointer to an IFUNC's
        // stub that mold writes as an IRELATIVE one. A file that one side alone loaded brings up to its own addresses.
        context->expected = their_relative + (context->documented[FOREIGN_CORPUS_REASON_SYMBOLIC_COPY] - symbolic_copies) +
                            (context->documented[FOREIGN_CORPUS_REASON_LOCAL_REFERENCE] - local_references) + (our_rows.count - before);
        const uint64_t collected = foreign_corpus_collected(context, context->expected);
        const bool within = context->relative + context->kept.addresses + collected >= context->expected && context->relative <= context->expected + context->extra.addresses + collected;
        result |= within || !context->lld ? 0 : BUSTER_FOREIGN_CORPUS_DIFFERS_RELATIVE;
        context->documented[FOREIGN_CORPUS_REASON_RELATIVE] += !within && !context->lld ? 1 : 0;
        arena_pop_to(arena, mark);
    }
    return result;
}

// Faults that a comparison has to see, planted one at a time into a copy of a library of ours.
typedef enum ForeignCorpusFault
{
    FOREIGN_CORPUS_FAULT_NONE,
    FOREIGN_CORPUS_FAULT_SWAPPED_VERSIONS,
    FOREIGN_CORPUS_FAULT_HIDDEN_VERSION,
    FOREIGN_CORPUS_FAULT_OTHER_LIBRARY,
    FOREIGN_CORPUS_FAULT_STRAY_SYMBOL,
    FOREIGN_CORPUS_FAULT_KNOWN_SYMBOL,
    FOREIGN_CORPUS_FAULT_SIZE,
    FOREIGN_CORPUS_FAULT_DROPPED_RELATIVE,
    FOREIGN_CORPUS_FAULT_OTHER_SLOT,
    FOREIGN_CORPUS_FAULTS,
} ForeignCorpusFault;

static const struct
{
    const char* name;
    uint32_t differs;
} foreign_corpus_faults[FOREIGN_CORPUS_FAULTS] = {
    [FOREIGN_CORPUS_FAULT_NONE] = { "no change", 0 },
    [FOREIGN_CORPUS_FAULT_SWAPPED_VERSIONS] = { "two exports with each other's versions", BUSTER_FOREIGN_CORPUS_DIFFERS_VERSIONS },
    [FOREIGN_CORPUS_FAULT_HIDDEN_VERSION] = { "a default version made hidden", BUSTER_FOREIGN_CORPUS_DIFFERS_VERSIONS },
    [FOREIGN_CORPUS_FAULT_OTHER_LIBRARY] = { "imports from another library", BUSTER_FOREIGN_CORPUS_DIFFERS_VERSIONS },
    [FOREIGN_CORPUS_FAULT_STRAY_SYMBOL] = { "a symbol of a name that no file defines", BUSTER_FOREIGN_CORPUS_DIFFERS_SYMBOLS },
    // The same change, with evidence for both names: files that one side alone loaded define them.
    [FOREIGN_CORPUS_FAULT_KNOWN_SYMBOL] = { "a symbol of a file that one side alone loaded", 0 },
    [FOREIGN_CORPUS_FAULT_SIZE] = { "a data symbol a byte longer", BUSTER_FOREIGN_CORPUS_DIFFERS_SYMBOLS },
    [FOREIGN_CORPUS_FAULT_DROPPED_RELATIVE] = { "a relative relocation left out", BUSTER_FOREIGN_CORPUS_DIFFERS_RELATIVE },
    [FOREIGN_CORPUS_FAULT_OTHER_SLOT] = { "a GOT slot for another import", BUSTER_FOREIGN_CORPUS_DIFFERS_RELOCATIONS },
};

// Changes `changed`, a copy that may be written, as `fault` says, and returns whether it had what the fault needs. A known
// symbol's old and new names go to `names`.
static bool foreign_corpus_plant(const DynamicTestImage* changed, ForeignCorpusFault fault, uint64_t names[2], Arena* arena)
{
    bool planted = fault == FOREIGN_CORPUS_FAULT_NONE;
    if (fault == FOREIGN_CORPUS_FAULT_SWAPPED_VERSIONS || fault == FOREIGN_CORPUS_FAULT_HIDDEN_VERSION)
    {
        const ForeignCorpusVersions versions = foreign_corpus_versions(changed, arena);
        Elf64_Half* indices = (Elf64_Half*)(uintptr_t)versions.indices;
        // The first two exports at default versions of the output's own that differ.
        uint64_t exports[2] = { 0 };
        uint32_t found = 0;
        for (uint64_t i = 1; found < 2 && i < versions.index_count; i += 1)
        {
            bool hidden = false;
            const ForeignCorpusVersion version = foreign_corpus_version(&versions, i, &hidden);
            if (version.name[0] != 0 && version.library[0] == 0 && !hidden && (found == 0 || indices[i] != indices[exports[0]]))
            {
                exports[found] = i;
                found += 1;
            }
        }
        planted = found == 2;
        if (planted && fault == FOREIGN_CORPUS_FAULT_SWAPPED_VERSIONS)
        {
            const Elf64_Half first = indices[exports[0]];
            indices[exports[0]] = indices[exports[1]];
            indices[exports[1]] = first;
        }
        else if (planted)
        {
            indices[exports[0]] |= 0x8000;
        }
    }
    else if (fault == FOREIGN_CORPUS_FAULT_OTHER_LIBRARY)
    {
        const Elf64_Shdr* needs = dynamic_test_section(changed, ".gnu.version_r");
        planted = needs != 0 && needs->sh_info >= 2;
        if (planted)
        {
            Elf64_Verneed* first = (Elf64_Verneed*)(uintptr_t)dynamic_test_bytes(changed, needs);
            Elf64_Verneed* second = (Elf64_Verneed*)(void*)((char*)first + first->vn_next);
            const Elf64_Word name = first->vn_file;
            first->vn_file = second->vn_file;
            second->vn_file = name;
        }
    }
    else if (fault == FOREIGN_CORPUS_FAULT_STRAY_SYMBOL || fault == FOREIGN_CORPUS_FAULT_KNOWN_SYMBOL || fault == FOREIGN_CORPUS_FAULT_SIZE)
    {
        const ForeignCorpusTable table = foreign_corpus_table(changed, ".symtab");
        const uint8_t type = fault == FOREIGN_CORPUS_FAULT_SIZE ? STT_OBJECT : STT_FUNC;
        for (uint64_t i = 1; !planted && i < table.count; i += 1)
        {
            Elf64_Sym* symbol = (Elf64_Sym*)(uintptr_t)&table.symbols[i];
            const char* name = foreign_corpus_symbol_name(changed, &table, i);
            planted = ELF64_ST_TYPE(symbol->st_info) == type && ELF64_ST_BIND(symbol->st_info) == STB_GLOBAL && symbol->st_shndx != SHN_UNDEF && strlen(name) > 2;
            if (planted && fault == FOREIGN_CORPUS_FAULT_SIZE)
            {
                symbol->st_size += 1;
            }
            else if (planted)
            {
                // The rest of its name after the first letter.
                names[0] = foreign_corpus_name_hash(name);
                names[1] = foreign_corpus_name_hash(name + 1);
                symbol->st_name += 1;
            }
        }
    }
    else if (fault == FOREIGN_CORPUS_FAULT_DROPPED_RELATIVE || fault == FOREIGN_CORPUS_FAULT_OTHER_SLOT)
    {
        const Elf64_Shdr* section = dynamic_test_section(changed, ".rela.dyn");
        Elf64_Rela* entries = (Elf64_Rela*)(uintptr_t)dynamic_test_bytes(changed, section);
        Elf64_Rela* slot = 0;
        for (uint64_t i = 0; !planted && entries != 0 && i < section->sh_size / sizeof(Elf64_Rela); i += 1)
        {
            const uint32_t type = ELF64_R_TYPE(entries[i].r_info);
            const uint64_t symbol = ELF64_R_SYM(entries[i].r_info);
            if (fault == FOREIGN_CORPUS_FAULT_DROPPED_RELATIVE && type == R_X86_64_RELATIVE)
            {
                entries[i].r_info = ELF64_R_INFO(0, R_X86_64_NONE);
                planted = true;
            }
            else if (fault == FOREIGN_CORPUS_FAULT_OTHER_SLOT && foreign_corpus_class(type) == FOREIGN_CORPUS_CLASS_SLOT && slot != 0)
            {
                slot->r_info = ELF64_R_INFO(symbol, ELF64_R_TYPE(slot->r_info));
                planted = true;
            }
            const ForeignCorpusTable table = foreign_corpus_table(changed, ".dynsym");
            // A strong import: a weak one without a version has no row.
            const bool strong = symbol != 0 && symbol < table.count && ELF64_ST_BIND(table.symbols[symbol].st_info) == STB_GLOBAL;
            slot = slot == 0 && strong && foreign_corpus_class(type) == FOREIGN_CORPUS_CLASS_SLOT ? &entries[i] : slot;
        }
    }
    return planted;
}

// Plants each fault into a copy of the output `file` and compares it with the original, under lld's rules: exactly what
// the fault changes has to differ, and nothing for the copy as it is.
static void foreign_corpus_planted(ForeignCorpus* corpus, String8 file, const char* detail)
{
    Arena* arena = corpus->arena;
    const DynamicTestImage ours = foreign_corpus_image(file);
    for (uint32_t fault = 0; fault < FOREIGN_CORPUS_FAULTS; fault += 1)
    {
        const uint64_t mark = arena->length;
        char* copy = arena_push(arena, file.length, 64);
        memcpy(copy, file.pointer, copy != 0 ? file.length : 0);
        const DynamicTestImage changed = foreign_corpus_image((String8){ .pointer = copy, .length = copy != 0 ? file.length : 0 });
        uint64_t names[2] = { 0 };
        const bool planted = changed.valid && foreign_corpus_plant(&changed, (ForeignCorpusFault)fault, names, arena);
        const uint64_t known = fault == FOREIGN_CORPUS_FAULT_KNOWN_SYMBOL ? 1 : 0;
        ForeignCorpusContext context = {
            .linker = "the changed copy",
            .lld = true,
            .quiet = true,
            .ours = &ours,
            .theirs = &changed,
            .extra = { .names = &names[0], .count = known },
            .kept = { .names = &names[1], .count = known },
        };
        const uint32_t differs = planted ? foreign_corpus_judge(&context, arena) : UINT32_MAX;
        char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 192];
        snprintf(what, sizeof(what), "%s, planted: %s, differs %#x, expected %#x", detail, foreign_corpus_faults[fault].name, differs, foreign_corpus_faults[fault].differs);
        foreign_test_expect(&corpus->tally, planted && differs == foreign_corpus_faults[fault].differs, "the comparison sees a planted fault, and it alone", what);
        arena_pop_to(arena, mark);
    }
}

// Makes a file's last loaded segment one with all of the file's bytes from its first on.
static Elf64_Phdr* foreign_corpus_segment_to_end(char* file, uint64_t length)
{
    const Elf64_Ehdr* header = (const Elf64_Ehdr*)(const void*)file;
    Elf64_Phdr* segments = (Elf64_Phdr*)(void*)(file + header->e_phoff);
    Elf64_Phdr* result = 0;
    for (uint32_t i = 0; i < header->e_phnum; i += 1)
    {
        result = segments[i].p_type == PT_LOAD && segments[i].p_offset < length ? &segments[i] : result;
    }
    if (result != 0)
    {
        result->p_filesz = length - result->p_offset;
        result->p_memsz = result->p_filesz;
    }
    return result;
}

// Garbage collection's excuse for a symbol that one side has alone (foreign_corpus_reach_test.c). Two files have copies of two definitions:
//
// - `shared`: the first file's refers to only_first and zfirst, the second's to nly_first and to step, which calls only_second.
//   Both refer to first.
// - `twice`: the first file's has a second name, `second`.
//
// The first of the two on the line is the one that is kept, so the same program linked in the other order is what another linker may
// make of it. And a program with a symbol renamed, by leaving out its first letter, is what a wrong one may make: ours loses the old
// name, so the new one is the only row that one side has alone. `with` is in a group with g, which _start calls. The first file's group
// `shared` also has a section without a name, which nothing refers to, and that alone calls by_unnamed.
static void foreign_corpus_planted_collection(ForeignCorpus* corpus)
{
    static const struct
    {
        const char* name;
        // Which link each side is: 0 for the first copies, and 1 for the second ones.
        uint32_t ours;
        uint32_t theirs;
        const char* renamed;
        // Whether both are links of a few functions, of which garbage collection may not differ in one.
        bool few;
        // Whether the renamed symbol is moved to the last bytes of a segment, and of the file.
        bool last;
        bool collects;
        bool whole_groups;
        bool same;
        // What the excused rows are.
        uint32_t copies;
        uint32_t further;
        uint32_t whole;
    } cases[] = {
        { "the same link", 0, 0, 0, false, false, true, true, true, 0, 0, 0 },
        { "the other copies", 0, 1, 0, false, false, true, true, true, 5, 1, 0 },
        { "the other copies, without --gc-sections", 0, 1, 0, false, false, false, true, false, 0, 0, 0 },
        { "the other copies, in a small program", 0, 1, 0, true, false, true, true, false, 0, 0, 0 },
        { "the name of a function that nothing refers to", 0, 0, "xunused", false, false, true, true, false, 0, 0, 0 },
        { "the name of a function that a dropped one calls", 0, 0, "xcalled", false, false, true, true, false, 0, 0, 0 },
        { "the name of a function that the other copy calls", 0, 0, "xstep", false, false, true, true, false, 0, 0, 0 },
        { "the name of a function that this one calls", 0, 0, "xonly_second", false, false, true, true, false, 0, 0, 0 },
        { "a name that no file defines", 0, 0, "f7", false, false, true, true, false, 0, 0, 0 },
        { "one copy's function with the name of the other copy's", 0, 0, "only_first", false, false, true, true, false, 0, 0, 0 },
        { "one copy's function with the name of one that both copies call", 0, 0, "zfirst", false, false, true, true, false, 0, 0, 0 },
        { "the other copy's second name, elsewhere", 1, 1, "xsecond", false, false, true, true, false, 0, 0, 0 },
        { "a function that its group keeps", 0, 0, "xwith", false, false, true, true, true, 0, 0, 1 },
        { "a function that its group doesn't keep", 0, 0, "xwith", false, false, true, false, false, 0, 0, 0 },
        { "another function with the name of one that its group keeps", 0, 0, "ywith", false, false, true, true, false, 0, 0, 0 },
        { "the name of a function that only a dropped section without a name calls", 0, 0, "xby_unnamed", false, false, true, false, false, 0, 0, 0 },
        { "a name at the end of the file, whose relocated field goes over it", 0, 0, "xcut", false, true, true, true, false, 0, 0, 0 },
    };
    static const char macro[] = ".macro function name\n.globl \\name\n.type \\name,@function\n\\name:\n.endm\n.macro done name\nret\n.size \\name,.-\\name\n.endm\n"
                                ".macro part name\n.section .text.\\name,\"ax\",@progbits\nfunction \\name\n.endm\n"
                                ".macro member name, group\n.section .text.\\name,\"axG\",@progbits,\\group,comdat\n.weak \\name\n.type \\name,@function\n\\name:\n.endm\n";
    static const char first_text[] =
        ".text\nfunction _start\ncall shared\ncall twice\ncall g\ndone _start\n"
        "function xunused\ndone xunused\nfunction xcalled\ndone xcalled\nfunction xstep\n.nops 5,1\ndone xstep\nfunction xonly_second\ndone xonly_second\n"
        "function xsecond\nnop\ndone xsecond\nfunction xwith\nnop\ncall first\nnop\ndone xwith\nfunction ywith\npush %rax\ncall first\nnop\ndone ywith\n"
        "function xby_unnamed\ndone xby_unnamed\nfunction xcut\ncall first\nret\n.size xcut,3\n"
        "member shared, shared\ncall only_first\ncall zfirst\ncall first\ndone shared\n"
        "member twice, twices\nfunction second\nnop\nret\n.size twice,.-twice\n.size second,.-second\n"
        "member g, g\ndone g\nmember with, g\nnop\ncall first\nnop\ndone with\nmember cut, g\ncall first\nret\n.size cut,3\n"
        ".section .text.unnamed,\"axG\",@progbits,shared,comdat\ncall by_unnamed\nret\n.text\n";
    static const char second_text[] = "member shared, shared\ncall step\ncall nly_first\ncall first\ndone shared\nmember twice, twice\nnop\ndone twice\n";
    static const char parts_text[] = "part only_first\nnop\nnop\ndone only_first\npart nly_first\nnop\nnop\ndone nly_first\npart zfirst\nnop\ndone zfirst\npart first\nnop\ndone first\n"
                                     "part step\ncall only_second\ndone step\npart only_second\ndone only_second\n"
                                     "part by_unnamed\ndone by_unnamed\npart unused\ndone unused\npart called\ndone called\npart dropped\ncall called\ndone dropped\n";
    static const struct
    {
        const char* name;
        const char* text;
        uint32_t functions;
    } sources[] = {
        { "many", first_text, 20400 },
        { "few", first_text, 200 },
        { "second", second_text, 0 },
        { "parts", parts_text, 0 },
    };
    Arena* arena = corpus->arena;
    const uint64_t mark = arena->length;
    char objects[BUSTER_ARRAY_LENGTH(sources)][BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
    char log[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
    snprintf(log, sizeof(log), "%s/collected.err", corpus->directory);
    bool ready = true;
    for (uint32_t o = 0; ready && o < BUSTER_ARRAY_LENGTH(sources); o += 1)
    {
        char source[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        snprintf(source, sizeof(source), "%s/collected_%s.s", corpus->directory, sources[o].name);
        snprintf(objects[o], sizeof(objects[o]), "%s/collected_%s.o", corpus->directory, sources[o].name);
        FILE* file = fopen(source, "w");
        ready = file != 0;
        if (file != 0)
        {
            fputs(macro, file);
            fputs(sources[o].text, file);
            for (uint32_t f = 0; f < sources[o].functions; f += 1)
            {
                fprintf(file, "function f%u\ndone f%u\n", f, f);
            }
            fputs(".section .note.GNU-stack,\"\",@progbits\n", file);
            char* assemble[] = { (char*)BUSTER_TEST_CC, (char*)"-c", source, (char*)"-o", objects[o], 0 };
            ready = fclose(file) == 0 && test_run(assemble, "/dev/null", log) == 0;
        }
    }
    // Many functions and few, each in both orders.
    String8 links[4] = { 0 };
    for (uint32_t l = 0; ready && l < BUSTER_ARRAY_LENGTH(links); l += 1)
    {
        char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        snprintf(output, sizeof(output), "%s/collected_%u", corpus->directory, l);
        char* first = objects[l / 2];
        char* arguments[] = {
            (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-static", (char*)"--gc-sections", (l & 1) == 0 ? first : objects[2], (l & 1) == 0 ? objects[2] : first, objects[3], (char*)"-o", output, 0,
        };
        ready = test_run(arguments, "/dev/null", log) == 0;
        links[l] = ready ? foreign_test_read(arena, output) : (String8){ 0 };
        ready = ready && foreign_corpus_image(links[l]).valid;
    }
    foreign_test_expect(&corpus->tally, ready, "link programs with one file's copies and with the other's", log);
    for (uint32_t c = 0; ready && c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        const uint64_t copy_mark = arena->length;
        const uint32_t size = cases[c].few ? 2 : 0;
        DynamicTestImage images[2] = { 0 };
        char* copies_of[2] = { 0 };
        uint32_t renamed = 0;
        for (uint32_t side = 0; side < 2; side += 1)
        {
            const String8 bytes = links[size + (side == 0 ? cases[c].ours : cases[c].theirs)];
            // A copy of its own, so that ASan sees a read behind it.
            char* copy = malloc(bytes.length);
            memcpy(copy, bytes.pointer, copy != 0 ? bytes.length : 0);
            copies_of[side] = copy;
            images[side] = foreign_corpus_image((String8){ .pointer = copy, .length = copy != 0 ? bytes.length : 0 });
            const ForeignCorpusTable table = foreign_corpus_table(&images[side], ".symtab");
            for (uint64_t i = 1; cases[c].renamed != 0 && i < table.count; i += 1)
            {
                if (strcmp(foreign_corpus_symbol_name(&images[side], &table, i), cases[c].renamed) == 0)
                {
                    Elf64_Sym* symbol = (Elf64_Sym*)(uintptr_t)&table.symbols[i];
                    symbol->st_name = side == 0 ? 0 : symbol->st_name + 1;
                    renamed += 1;
                    if (cases[c].last)
                    {
                        Elf64_Phdr* segment = foreign_corpus_segment_to_end(copy, bytes.length);
                        symbol->st_value = segment != 0 ? segment->p_vaddr + segment->p_filesz - symbol->st_size : symbol->st_value;
                        // The call's opcode, so that all of its bytes are right but for those of the field.
                        copy[bytes.length - symbol->st_size] = (char)0xe8;
                    }
                }
            }
        }
        char* files[] = { objects[cases[c].few ? 1 : 0], objects[2], objects[3] };
        const ForeignCorpusLoaded loaded = { .files = files, .count = BUSTER_ARRAY_LENGTH(files), .collects = cases[c].collects };
        ForeignCorpusContext context = {
            .linker = "the changed copy",
            .lld = true,
            .whole_groups = cases[c].whole_groups,
            .quiet = true,
            .ours = &images[0],
            .theirs = &images[1],
            .loaded = &loaded,
        };
        const bool planted = images[0].valid && images[1].valid && renamed == (cases[c].renamed != 0 ? 2 : 0);
        const uint32_t differs = planted ? foreign_corpus_judge(&context, arena) : UINT32_MAX;
        const uint64_t copies = context.documented[FOREIGN_CORPUS_REASON_COPY_KEPT];
        const uint64_t further = context.documented[FOREIGN_CORPUS_REASON_COLLECTED];
        const uint64_t whole = context.documented[FOREIGN_CORPUS_REASON_WHOLE_GROUP];
        const bool excused = !cases[c].same || (copies == cases[c].copies && further == cases[c].further && whole == cases[c].whole);
        char what[256];
        snprintf(what, sizeof(what), "%s: differs %#x, excused %" PRIu64 " of copies, %" PRIu64 " further and %" PRIu64 " of whole groups", cases[c].name, differs, copies, further, whole);
        foreign_test_expect(&corpus->tally, excused && differs == (cases[c].same ? 0 : BUSTER_FOREIGN_CORPUS_DIFFERS_SYMBOLS), "garbage collection excuses only a definition with a chain", what);
        foreign_corpus_free_copies(&context.copies);
        free(copies_of[0]);
        free(copies_of[1]);
        arena_pop_to(arena, copy_mark);
    }
    arena_pop_to(arena, mark);
}

// The comparison of link-foreign's file with one reference linker's (see the top of foreign_corpus_test.c), with the
// files that each says it loaded.
static void foreign_corpus_compare(ForeignCorpus* corpus, const DynamicTestImage* ours, const ForeignCorpusLoaded* our_files, String8 file,
                                   const ForeignCorpusLoaded* their_files, const char* linker, const char* detail)
{
    static const struct
    {
        uint32_t differs;
        const char* what;
    } checks[] = {
        { BUSTER_FOREIGN_CORPUS_DIFFERS_SYMBOLS, "the same symbols with the same sizes" },
        { BUSTER_FOREIGN_CORPUS_DIFFERS_DYNAMIC, "the same dynamic section" },
        { BUSTER_FOREIGN_CORPUS_DIFFERS_VERSIONS, "the same dynamic symbols at the same versions" },
        { BUSTER_FOREIGN_CORPUS_DIFFERS_DISTINCT, "each IRELATIVE relocation writes a place of its own" },
        { BUSTER_FOREIGN_CORPUS_DIFFERS_RELOCATIONS, "the same dynamic relocations by symbol and class" },
        { BUSTER_FOREIGN_CORPUS_DIFFERS_RELATIVE, "as many relative relocations as lld" },
    };
    Arena* arena = corpus->arena;
    const uint64_t mark = arena->length;
    const DynamicTestImage theirs = foreign_corpus_image(file);
    char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
    snprintf(what, sizeof(what), "%s, against %s", detail, linker);
    // An output the comparison can't read would compare as nothing against nothing.
    foreign_test_expect(&corpus->tally, ours->valid && theirs.valid, "read both outputs' headers", what);
    foreign_test_expect(&corpus->tally, our_files->count != 0 && their_files->count != 0, "each linker's --trace names the files it loaded", what);
    if (ours->valid && theirs.valid)
    {
        ForeignCorpusContext context = {
            .linker = linker,
            .mold = strstr(linker, "mold") != 0,
            .lld = strstr(linker, "lld") != 0,
            .whole_groups = strstr(linker, "lld") != 0 || strcmp(linker, "ld") == 0 || strcmp(linker, "ld.bfd") == 0,
            .ours = ours,
            .theirs = &theirs,
            .loaded = our_files,
        };
        // mold's --trace names each member of an archive that it reads, loaded or not, which is no evidence.
        if (!context.mold)
        {
            context.extra = foreign_corpus_evidence(our_files, their_files, arena);
            context.kept = foreign_corpus_evidence(their_files, our_files, arena);
        }
        printf("  %s:\n", what);
        const uint32_t differs = foreign_corpus_judge(&context, arena);
        foreign_test_expect(&corpus->tally, !context.extra.overflow && !context.kept.overflow, "room for the names of the files that one linker alone loaded", what);
        for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(checks); c += 1)
        {
            char counts[BUSTER_FOREIGN_TEST_PATH_BYTES + 192];
            snprintf(counts, sizeof(counts), "%s: %" PRIu64 " relative relocations against %" PRIu64, what, context.relative, context.expected);
            foreign_test_expect(&corpus->tally, (differs & checks[c].differs) == 0, checks[c].what,
                                checks[c].differs == BUSTER_FOREIGN_CORPUS_DIFFERS_RELATIVE ? counts : what);
        }
        if (context.extra.files + context.kept.files != 0)
        {
            printf("    link-foreign loaded %" PRIu64 " files that %s didn't, which loaded %" PRIu64 " others\n", context.extra.files, linker, context.kept.files);
        }
        for (uint32_t reason = 1; reason < FOREIGN_CORPUS_REASONS; reason += 1)
        {
            if (context.documented[reason] != 0)
            {
                printf("    %s differs, as documented: %" PRIu64 ": %s\n", linker, context.documented[reason], foreign_corpus_reasons[reason]);
            }
        }
        foreign_corpus_free_copies(&context.copies);
    }
    arena_pop_to(arena, mark);
}
