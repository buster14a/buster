// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

//
// A look at an output's contents for test-foreign-corpus (foreign_corpus_test.c includes this file): whether the relocated
// fields hold what they should, for a part of them. It is a sample that catches wrong fields, not a second linker.
//
// It reads the input files that the link loaded, with a reader of its own (foreign_corpus_object), and takes the sections
// whose place in the output is sure: those that define a strong global function or object, outside COMDAT groups, whose name
// is once in the output's symbol table. There it checks:
//   - that every byte outside the relocated fields, and the instructions that a linker may rewrite with them, is the
//     input's;
//   - direct fields: a relative or an absolute one reaches its symbol, or the symbol's PLT stub;
//   - addresses of 64 bits: in place, or by the dynamic relocation there;
//   - loads and calls through the GOT: the slot is the symbol's, or the instruction was rewritten to reach the symbol.
// It skips, and counts by reason, thread-local fields, those to sections whose place isn't sure (merged strings and
// constants among them), and those to names that are more than once in the output or have no definition there.

typedef enum ForeignCorpusField
{
    FOREIGN_CORPUS_FIELD_DIRECT,
    FOREIGN_CORPUS_FIELD_ADDRESS,
    FOREIGN_CORPUS_FIELD_SLOT,
    FOREIGN_CORPUS_FIELD_REWRITTEN,
    FOREIGN_CORPUS_FIELDS,
    FOREIGN_CORPUS_FIELD_THREAD = FOREIGN_CORPUS_FIELDS,
    FOREIGN_CORPUS_FIELD_PLACELESS,
    FOREIGN_CORPUS_FIELD_NAME,
    FOREIGN_CORPUS_FIELD_OTHER,
    FOREIGN_CORPUS_FIELD_KINDS,
} ForeignCorpusField;

static const char* const foreign_corpus_field_names[FOREIGN_CORPUS_FIELD_KINDS] = {
    "direct", "64-bit addresses", "GOT slots", "GOT loads and calls rewritten", "thread-local", "to sections without a sure place", "to names without one sure definition", "others",
};

typedef struct ForeignCorpusCoverage ForeignCorpusCoverage;
struct ForeignCorpusCoverage
{
    uint64_t sections;
    uint64_t checked_sections;
    // The fields of all loaded sections, and by kind those of the checked ones: checked for the first kinds, skipped for
    // the others.
    uint64_t fields;
    uint64_t kinds[FOREIGN_CORPUS_FIELD_KINDS];
    uint64_t wrong;
    // Where the file has the value of the first field checked of each kind, for the planted faults, 0 for none.
    uint64_t first[FOREIGN_CORPUS_FIELDS];
};

// A dynamic relocation of an output, by the place that it writes: its type and symbol, its addend, and where the file has
// that.
typedef struct ForeignCorpusPlaced ForeignCorpusPlaced;
struct ForeignCorpusPlaced
{
    uint64_t place;
    uint64_t addend;
    uint64_t file;
    uint32_t type;
    uint32_t symbol;
};

// What the checks need of an output: its symbols by their names' hashes, with the first key of each value of the hashes'
// top bits, and its dynamic relocations by place.
typedef struct ForeignCorpusOutput ForeignCorpusOutput;
struct ForeignCorpusOutput
{
    const DynamicTestImage* image;
    ForeignCorpusTable symbols;
    ForeignCorpusTable dynamic;
    ForeignCorpusKey* keys;
    uint64_t key_count;
    uint64_t* starts;
    uint32_t shift;
    ForeignCorpusPlaced* placed;
    uint64_t placed_count;
    bool ready;
};

// The bytes of an output at an address, or 0 where the file doesn't have `size` of them.
static const uint8_t* foreign_corpus_at(const DynamicTestImage* image, uint64_t address, uint64_t size)
{
    const uint8_t* result = 0;
    for (uint32_t i = 0; result == 0 && i < image->header->e_phnum; i += 1)
    {
        const Elf64_Phdr* segment = &image->program_headers[i];
        const bool holds = segment->p_type == PT_LOAD && address >= segment->p_vaddr && segment->p_filesz >= size && address - segment->p_vaddr <= segment->p_filesz - size;
        result = holds && segment->p_offset + segment->p_filesz <= image->file.length ? (const uint8_t*)image->file.pointer + segment->p_offset + (address - segment->p_vaddr) : 0;
    }
    return result;
}

static int64_t foreign_corpus_signed(const uint8_t* bytes, uint32_t size)
{
    int32_t narrow = 0;
    int64_t wide = 0;
    memcpy(size == 8 ? (void*)&wide : (void*)&narrow, bytes, size == 8 ? 8 : 4);
    return size == 8 ? wide : narrow;
}

static ForeignCorpusOutput foreign_corpus_output(const DynamicTestImage* image, Arena* arena)
{
    ForeignCorpusOutput result = {
        .image = image,
        .symbols = foreign_corpus_table(image, ".symtab"),
        .dynamic = foreign_corpus_table(image, ".dynsym"),
    };
    const uint32_t bits = result.symbols.count < 256 ? 8 : 63 - (uint32_t)__builtin_clzll(result.symbols.count);
    const uint64_t buckets = 1ull << bits;
    uint64_t entries = 0;
    foreign_corpus_relative(image, &entries);
    result.shift = 64 - bits;
    result.starts = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, buckets + 1);
    result.keys = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusKey, result.symbols.count + 1);
    result.placed = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusPlaced, entries + 1);
    const uint64_t mark = arena->length;
    ForeignCorpusKey* scratch = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusKey, result.symbols.count + 1);
    uint64_t* counts = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, 65536);
    result.ready = result.starts != 0 && result.keys != 0 && result.placed != 0 && scratch != 0 && counts != 0 && result.symbols.count != 0;
    for (uint64_t i = 1; result.ready && i < result.symbols.count; i += 1)
    {
        const uint8_t type = ELF64_ST_TYPE(result.symbols.symbols[i].st_info);
        const char* name = foreign_corpus_symbol_name(image, &result.symbols, i);
        if (type != STT_FILE && type != STT_SECTION && name[0] != 0)
        {
            result.keys[result.key_count] = (ForeignCorpusKey){ .hash = foreign_corpus_name_hash(name), .row = i };
            result.key_count += 1;
        }
    }
    if (result.ready)
    {
        foreign_corpus_sort_keys(result.keys, scratch, result.key_count, counts);
        uint64_t key = 0;
        for (uint64_t b = 0; b <= buckets; b += 1)
        {
            while (key < result.key_count && result.keys[key].hash >> result.shift < b)
            {
                key += 1;
            }
            result.starts[b] = key;
        }
    }
    arena_pop_to(arena, mark);
    for (uint32_t s = 0; result.ready && s < BUSTER_ARRAY_LENGTH(foreign_corpus_relocation_sections); s += 1)
    {
        const Elf64_Shdr* section = dynamic_test_section(image, foreign_corpus_relocation_sections[s]);
        const Elf64_Rela* relocations = (const Elf64_Rela*)dynamic_test_bytes(image, section);
        for (uint64_t i = 0; relocations != 0 && i < section->sh_size / sizeof(Elf64_Rela); i += 1)
        {
            result.placed[result.placed_count] = (ForeignCorpusPlaced){
                .place = relocations[i].r_offset,
                .addend = (uint64_t)relocations[i].r_addend,
                .file = section->sh_offset + i * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_addend),
                .type = ELF64_R_TYPE(relocations[i].r_info),
                .symbol = (uint32_t)ELF64_R_SYM(relocations[i].r_info),
            };
            result.placed_count += 1;
        }
    }
    const Elf64_Shdr* relr = dynamic_test_section(image, ".relr.dyn");
    const uint64_t* words = (const uint64_t*)dynamic_test_bytes(image, relr);
    uint64_t base = 0;
    for (uint64_t i = 0; result.ready && words != 0 && i < relr->sh_size / sizeof(uint64_t); i += 1)
    {
        const bool address = (words[i] & 1) == 0;
        for (uint32_t bit = 0; bit < (address ? 1u : 63u); bit += 1)
        {
            const uint64_t place = address ? words[i] : base + bit * sizeof(uint64_t);
            const uint8_t* bytes = address || ((words[i] >> (bit + 1)) & 1) != 0 ? foreign_corpus_at(image, place, 8) : 0;
            if (bytes != 0)
            {
                result.placed[result.placed_count] = (ForeignCorpusPlaced){
                    .place = place,
                    .addend = (uint64_t)foreign_corpus_signed(bytes, 8),
                    .file = (uint64_t)(bytes - (const uint8_t*)image->file.pointer),
                    .type = R_X86_64_RELATIVE,
                };
                result.placed_count += 1;
            }
        }
        base = address ? words[i] + sizeof(uint64_t) : base + 63 * sizeof(uint64_t);
    }
    if (result.placed_count != 0)
    {
        qsort(result.placed, result.placed_count, sizeof(ForeignCorpusPlaced), foreign_corpus_compare_addresses);
    }
    return result;
}

// The output's only symbol of a name, or 0 where it has none or several.
static const Elf64_Sym* foreign_corpus_only(const ForeignCorpusOutput* output, const char* name)
{
    const uint64_t hash = foreign_corpus_name_hash(name);
    const uint64_t end = output->starts[(hash >> output->shift) + 1];
    uint64_t at = output->starts[hash >> output->shift];
    while (at < end && output->keys[at].hash < hash)
    {
        at += 1;
    }
    const bool one = at < end && output->keys[at].hash == hash && (at + 1 == end || output->keys[at + 1].hash != hash);
    return one ? &output->symbols.symbols[output->keys[at].row] : 0;
}

static const ForeignCorpusPlaced* foreign_corpus_placed_at(const ForeignCorpusOutput* output, uint64_t place)
{
    return output->placed_count != 0 ? bsearch(&place, output->placed, output->placed_count, sizeof(ForeignCorpusPlaced), foreign_corpus_compare_addresses) : 0;
}

// What a field's symbol is in the output: its name for one that the loader binds by it, and its address if that is sure.
typedef struct ForeignCorpusTarget ForeignCorpusTarget;
struct ForeignCorpusTarget
{
    const char* name;
    uint64_t address;
    bool known;
    // Why a field to it is skipped, or FOREIGN_CORPUS_FIELDS for one that is checked.
    ForeignCorpusField skipped;
};

// Whether a pointer that the loader or the linker writes at `place` is the target's: by the relocation there, by the
// target's name or its address, or by the bytes. The value's place in the file goes to `file`.
static bool foreign_corpus_points(const ForeignCorpusOutput* output, uint64_t place, const ForeignCorpusTarget* target, int64_t addend, uint64_t* file)
{
    const DynamicTestImage* image = output->image;
    const ForeignCorpusPlaced* placed = foreign_corpus_placed_at(output, place);
    const uint8_t* bytes = foreign_corpus_at(image, place, 8);
    const uint64_t wanted = target->address + (uint64_t)addend;
    bool result = false;
    if (placed != 0 && placed->symbol != 0)
    {
        *file = placed->file;
        result = strcmp(foreign_corpus_symbol_name(image, &output->dynamic, placed->symbol), target->name) == 0 && placed->addend == (uint64_t)addend;
    }
    else if (placed != 0)
    {
        *file = placed->file;
        result = target->known && placed->addend == wanted;
    }
    else if (bytes != 0)
    {
        *file = (uint64_t)(bytes - (const uint8_t*)image->file.pointer);
        result = target->known && (uint64_t)foreign_corpus_signed(bytes, 8) == wanted;
    }
    return result;
}

// Whether code or data that takes `address` for the target reaches it: directly, or through a PLT stub, whose jmp is
// among its first bytes.
static bool foreign_corpus_reaches(const ForeignCorpusOutput* output, uint64_t address, const ForeignCorpusTarget* target)
{
    bool result = target->known && address == target->address;
    const Elf64_Shdr* section = result ? 0 : foreign_corpus_section_at(output->image, address);
    const bool stubs = section != 0 && (section->sh_flags & SHF_EXECINSTR) != 0 && strstr(output->image->names + section->sh_name, "plt") != 0;
    const uint64_t left = stubs ? section->sh_addr + section->sh_size - address : 0;
    const uint64_t size = left < 16 ? left : 16;
    const uint8_t* bytes = stubs ? foreign_corpus_at(output->image, address, size) : 0;
    bool jumps = false;
    for (uint32_t k = 0; bytes != 0 && !jumps && k + 6 <= size; k += 1)
    {
        jumps = bytes[k] == 0xff && bytes[k + 1] == 0x25;
        uint64_t file = 0;
        result = jumps && foreign_corpus_points(output, address + k + 6 + (uint64_t)foreign_corpus_signed(bytes + k + 2, 4), target, 0, &file);
    }
    return result;
}

// The bytes before and after a thread-local field's offset that a linker may rewrite with it, or 0 for another type.
static uint32_t foreign_corpus_thread_bytes(uint32_t type, uint32_t* before)
{
    *before = type == R_X86_64_TLSGD ? 4 : type == R_X86_64_TLSLD || type == R_X86_64_GOTTPOFF || type == R_X86_64_GOTPC32_TLSDESC ? 3 : 0;
    return type == R_X86_64_TLSGD                                                                                            ? 12 :
           type == R_X86_64_TLSLD                                                                                            ? 10 :
           type == R_X86_64_TLSDESC_CALL                                                                                     ? 2 :
           type == R_X86_64_DTPOFF64 || type == R_X86_64_TPOFF64 || type == R_X86_64_DTPMOD64                                ? 8 :
           type == R_X86_64_GOTTPOFF || type == R_X86_64_GOTPC32_TLSDESC || type == R_X86_64_TPOFF32 || type == R_X86_64_DTPOFF32 ? 4 :
                                                                                                                                0;
}

// One relocated field: where it is in the input's section and the output, and what it should reach.
typedef struct ForeignCorpusChecked ForeignCorpusChecked;
struct ForeignCorpusChecked
{
    const uint8_t* input;
    const uint8_t* output;
    uint64_t size;
    uint64_t offset;
    uint64_t address;
    int64_t addend;
    uint32_t type;
    ForeignCorpusTarget target;
};

// A load or a call through the GOT: the field reaches the target's slot, or the instruction was rewritten and reaches the
// target itself.
static bool foreign_corpus_check_got(const ForeignCorpusOutput* output, const ForeignCorpusChecked* field, ForeignCorpusField* kind, uint64_t* file)
{
    const uint8_t* before = field->offset >= 2 ? field->input + field->offset - 2 : 0;
    const uint8_t* after = field->offset >= 2 ? field->output + field->offset - 2 : 0;
    const int64_t value = foreign_corpus_signed(field->output + field->offset, 4);
    const uint64_t relative = field->address + (uint64_t)value - (uint64_t)field->addend;
    const bool rewritten = before != 0 && memcmp(before, after, 2) != 0;
    bool result = false;
    *kind = rewritten ? FOREIGN_CORPUS_FIELD_REWRITTEN : FOREIGN_CORPUS_FIELD_SLOT;
    *file = (uint64_t)(field->output + field->offset - (const uint8_t*)output->image->file.pointer);
    if (!rewritten)
    {
        uint64_t slot = 0;
        result = foreign_corpus_in_got(output->image, relative) && foreign_corpus_points(output, relative, &field->target, 0, &slot);
    }
    else if (after[0] == 0xe9)
    {
        // jmp *slot(%rip) became jmp target and a byte more: the field begins a byte earlier.
        *file -= 1;
        result = foreign_corpus_reaches(output, field->address + 3 + (uint64_t)foreign_corpus_signed(after + 1, 4), &field->target);
    }
    else if (after[0] == 0x8d || ((after[0] == 0x67 || after[0] == 0x40) && after[1] == 0xe8))
    {
        // mov slot(%rip) became lea target(%rip), or call *slot(%rip) became call target with a prefix that does nothing.
        result = foreign_corpus_reaches(output, relative, &field->target);
    }
    else if (after[0] == 0xc7 || after[0] == 0x81 || after[0] == 0xf7)
    {
        // The address as an immediate, where it is fixed.
        result = field->target.known && (uint64_t)value == field->target.address;
    }
    return result;
}

// Checks one field, and returns its kind. `file` gets where the output's file has the value.
static ForeignCorpusField foreign_corpus_check_field(const ForeignCorpusOutput* output, const ForeignCorpusChecked* field, bool* right, uint64_t* file)
{
    ForeignCorpusField result = field->target.skipped;
    const uint32_t type = field->type;
    const uint32_t size = type == R_X86_64_64 || type == R_X86_64_PC64 ? 8 : 4;
    uint32_t before = 0;
    *right = true;
    if (foreign_corpus_thread_bytes(type, &before) != 0 || strcmp(field->target.name, "__tls_get_addr") == 0)
    {
        // The call is a part of the general and local dynamic sequences, which are rewritten as a whole.
        result = FOREIGN_CORPUS_FIELD_THREAD;
    }
    else if (type != R_X86_64_PC32 && type != R_X86_64_PLT32 && type != R_X86_64_PC64 && type != R_X86_64_32 && type != R_X86_64_32S && type != R_X86_64_64 &&
             type != R_X86_64_GOTPCREL && type != R_X86_64_GOTPCRELX && type != R_X86_64_REX_GOTPCRELX)
    {
        result = FOREIGN_CORPUS_FIELD_OTHER;
    }
    else if (result == FOREIGN_CORPUS_FIELDS && field->offset + size <= field->size)
    {
        const int64_t value = foreign_corpus_signed(field->output + field->offset, size);
        *file = (uint64_t)(field->output + field->offset - (const uint8_t*)output->image->file.pointer);
        if (type == R_X86_64_64)
        {
            result = FOREIGN_CORPUS_FIELD_ADDRESS;
            *right = foreign_corpus_points(output, field->address, &field->target, field->addend, file) ||
                     (foreign_corpus_placed_at(output, field->address) == 0 && foreign_corpus_reaches(output, (uint64_t)value - (uint64_t)field->addend, &field->target));
        }
        else if (type == R_X86_64_GOTPCREL || type == R_X86_64_GOTPCRELX || type == R_X86_64_REX_GOTPCRELX)
        {
            *right = foreign_corpus_check_got(output, field, &result, file);
        }
        else
        {
            const bool absolute = type == R_X86_64_32 || type == R_X86_64_32S;
            const uint64_t reached = (absolute ? (type == R_X86_64_32 ? (uint32_t)value : (uint64_t)value) : field->address + (uint64_t)value) - (uint64_t)field->addend;
            result = FOREIGN_CORPUS_FIELD_DIRECT;
            *right = foreign_corpus_reaches(output, reached, &field->target);
        }
    }
    return result;
}

// Checks the sections of one loaded file against the output.
static void foreign_corpus_check_object(const ForeignCorpusOutput* output, String8 file, const char* path, ForeignCorpusCoverage* coverage, bool quiet, Arena* arena)
{
    const uint64_t mark = arena->length;
    const ForeignCorpusObject object = foreign_corpus_object(file);
    const DynamicTestImage* image = output->image;
    // Where the output has each section, for those whose place is sure, else 0.
    uint64_t* bases = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, object.section_count + 1);
    ForeignCorpusTarget* targets = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusTarget, object.symbol_count + 1);
    const bool ready = bases != 0 && targets != 0 && object.symbol_count != 0;
    memset(bases, 0, bases != 0 ? (object.section_count + 1) * sizeof(uint64_t) : 0);
    for (uint64_t i = object.first_global; ready && i < object.symbol_count; i += 1)
    {
        const ForeignCorpusSymbol* symbol = &object.symbols[i];
        const uint8_t type = ELF64_ST_TYPE(symbol->st_info);
        const uint64_t section = foreign_corpus_object_section(&object, i);
        const bool strong = section != 0 && ELF64_ST_BIND(symbol->st_info) == STB_GLOBAL && (type == STT_FUNC || type == STT_OBJECT) &&
                            (object.sections[section].sh_flags & (SHF_ALLOC | SHF_GROUP | SHF_MERGE | SHF_TLS)) == SHF_ALLOC;
        const Elf64_Sym* only = strong ? foreign_corpus_only(output, foreign_corpus_object_name(&object, i)) : 0;
        if (only != 0 && only->st_shndx != SHN_UNDEF && only->st_shndx != SHN_ABS && ELF64_ST_TYPE(only->st_info) == type && only->st_size == symbol->st_size)
        {
            const uint64_t base = only->st_value - symbol->st_value;
            const uint64_t alignment = object.sections[section].sh_addralign;
            if ((bases[section] != 0 && bases[section] != base) || (alignment > 1 && base % alignment != 0))
            {
                coverage->wrong += 1;
                if (!quiet && coverage->wrong <= 8)
                {
                    printf("    %s: section %s is at two places, or not at its alignment, by its symbol %s\n", path, foreign_corpus_section_name(&object, section),
                           foreign_corpus_object_name(&object, i));
                }
            }
            bases[section] = base;
        }
    }
    for (uint64_t i = 0; ready && i < object.symbol_count; i += 1)
    {
        const ForeignCorpusSymbol* symbol = &object.symbols[i];
        const uint64_t section = foreign_corpus_object_section(&object, i);
        const char* name = foreign_corpus_object_name(&object, i);
        ForeignCorpusTarget target = { .name = name, .skipped = FOREIGN_CORPUS_FIELDS };
        if (ELF64_ST_BIND(symbol->st_info) == STB_LOCAL)
        {
            target.known = section != 0 && bases[section] != 0 && ELF64_ST_TYPE(symbol->st_info) != STT_GNU_IFUNC;
            target.address = bases[section] + symbol->st_value;
            target.skipped = target.known ? FOREIGN_CORPUS_FIELDS : FOREIGN_CORPUS_FIELD_PLACELESS;
        }
        else
        {
            // An import's name isn't in some linkers' .symtab: the loader binds it by its name in .dynsym.
            const Elf64_Sym* only = foreign_corpus_only(output, name);
            const bool defined = only != 0 && only->st_shndx != SHN_UNDEF;
            const bool imported = !defined && symbol->st_shndx == SHN_UNDEF && ELF64_ST_BIND(symbol->st_info) == STB_GLOBAL && output->dynamic.count != 0;
            target.known = defined;
            target.address = defined ? only->st_value : 0;
            target.skipped = (defined && ELF64_ST_TYPE(only->st_info) != STT_GNU_IFUNC && ELF64_ST_TYPE(only->st_info) != STT_TLS && strchr(name, '@') == 0) ||
                                     (imported && only != 0) ?
                                 FOREIGN_CORPUS_FIELDS :
                                 FOREIGN_CORPUS_FIELD_NAME;
        }
        targets[i] = target;
    }
    // Each loaded section's relocations, one section of them for each.
    uint64_t* relocations = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, object.section_count + 1);
    memset(relocations, 0, relocations != 0 ? (object.section_count + 1) * sizeof(uint64_t) : 0);
    for (uint64_t s = 1; ready && relocations != 0 && s < object.section_count; s += 1)
    {
        const ForeignCorpusSection* section = &object.sections[s];
        const bool loaded = section->sh_type == SHT_RELA && section->sh_info < object.section_count && foreign_corpus_inside(file, section) &&
                            (object.sections[section->sh_info].sh_flags & SHF_ALLOC) != 0;
        relocations[section->sh_info < object.section_count ? section->sh_info : 0] = loaded ? s : relocations[section->sh_info < object.section_count ? section->sh_info : 0];
        coverage->fields += loaded ? section->sh_size / sizeof(Elf64_Rela) : 0;
    }
    for (uint64_t s = 1; ready && relocations != 0 && s < object.section_count; s += 1)
    {
        const ForeignCorpusSection* section = &object.sections[s];
        const bool loaded = section->sh_type == SHT_PROGBITS && (section->sh_flags & SHF_ALLOC) != 0 && section->sh_size != 0 && foreign_corpus_inside(file, section);
        coverage->sections += loaded ? 1 : 0;
        const uint8_t* input = (const uint8_t*)file.pointer + section->sh_offset;
        const uint8_t* actual = loaded && bases[s] != 0 ? foreign_corpus_at(image, bases[s], section->sh_size) : 0;
        const uint64_t copy_mark = arena->length;
        uint8_t* expected = actual != 0 ? arena_push(arena, section->sh_size, 1) : 0;
        if (expected != 0)
        {
            coverage->checked_sections += 1;
            memcpy(expected, input, section->sh_size);
            const ForeignCorpusSection* relocated = &object.sections[relocations[s]];
            const ForeignCorpusRela* entries = (const ForeignCorpusRela*)(const void*)(file.pointer + relocated->sh_offset);
            for (uint64_t r = 0; relocations[s] != 0 && r < relocated->sh_size / sizeof(Elf64_Rela); r += 1)
            {
                const uint32_t type = ELF64_R_TYPE(entries[r].r_info);
                const uint64_t symbol = ELF64_R_SYM(entries[r].r_info);
                const uint64_t offset = entries[r].r_offset;
                if (type != R_X86_64_NONE && offset < section->sh_size && symbol < object.symbol_count)
                {
                    const ForeignCorpusChecked field = {
                        .input = input,
                        .output = actual,
                        .size = section->sh_size,
                        .offset = offset,
                        .address = bases[s] + offset,
                        .addend = entries[r].r_addend,
                        .type = type,
                        .target = targets[symbol],
                    };
                    bool right = true;
                    uint64_t at = 0;
                    const ForeignCorpusField kind = foreign_corpus_check_field(output, &field, &right, &at);
                    coverage->kinds[kind] += 1;
                    if (kind < FOREIGN_CORPUS_FIELDS && coverage->first[kind] == 0)
                    {
                        coverage->first[kind] = at;
                    }
                    coverage->wrong += right ? 0 : 1;
                    if (!right && !quiet && coverage->wrong <= 8)
                    {
                        printf("    %s: %s+%#" PRIx64 " doesn't reach %s%+" PRId64 " (relocation type %u, at %#" PRIx64 ")\n", path, foreign_corpus_section_name(&object, s), offset,
                               targets[symbol].name[0] != 0 ? targets[symbol].name : "a local symbol", field.addend, type, field.address);
                    }
                    // The field and what a linker may rewrite with it aren't the input's bytes.
                    uint32_t before = 0;
                    const uint32_t thread = foreign_corpus_thread_bytes(type, &before);
                    const bool got = type == R_X86_64_GOTPCRELX || type == R_X86_64_REX_GOTPCRELX;
                    const uint64_t begin = thread != 0 ? before : got ? 3 : 0;
                    const uint64_t width = thread != 0 ? thread : type == R_X86_64_64 || type == R_X86_64_PC64 || type == R_X86_64_SIZE64 ? 8 : 4;
                    const uint64_t first = offset > begin ? offset - begin : 0;
                    const uint64_t last = offset + width < section->sh_size ? offset + width : section->sh_size;
                    memcpy(expected + first, actual + first, last - first);
                }
            }
            const bool same = memcmp(expected, actual, section->sh_size) == 0;
            coverage->wrong += same ? 0 : 1;
            if (!same && !quiet && coverage->wrong <= 8)
            {
                printf("    %s: section %s at %#" PRIx64 " has other bytes outside its relocated fields\n", path, foreign_corpus_section_name(&object, s), bases[s]);
            }
        }
        arena_pop_to(arena, copy_mark);
    }
    arena_pop_to(arena, mark);
}

// Checks an output against the files in `loaded` (foreign_corpus_loaded). The fields that are wrong are counted, and the
// first ones printed unless `quiet`.
static ForeignCorpusCoverage foreign_corpus_contents(const DynamicTestImage* image, const ForeignCorpusLoaded* loaded, bool quiet, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignCorpusCoverage result = { 0 };
    const ForeignCorpusOutput output = foreign_corpus_output(image, arena);
    char archive_path[PATH_MAX + 16] = { 0 };
    for (uint64_t i = 0; output.ready && i < loaded->count;)
    {
        // The members of one archive follow each other: it is read once for all of them.
        char path[PATH_MAX + 16];
        snprintf(path, sizeof(path), "%s", loaded->files[i]);
        const uint64_t length = strlen(path);
        char* member = length != 0 && path[length - 1] == ')' ? strrchr(path, '(') : 0;
        if (member != 0)
        {
            *member = 0;
        }
        snprintf(archive_path, sizeof(archive_path), "%s", path);
        const String8 file = foreign_corpus_map(archive_path);
        if (member == 0)
        {
            foreign_corpus_check_object(&output, file, path, &result, quiet, arena);
            i += 1;
        }
        else
        {
            const uint64_t prefix = strlen(archive_path);
            uint64_t end = i;
            while (end < loaded->count && strncmp(loaded->files[end], archive_path, prefix) == 0 && loaded->files[end][prefix] == '(')
            {
                end += 1;
            }
            ForeignCorpusMember found;
            String8 long_names = { 0 };
            uint64_t at = 8;
            while (foreign_corpus_next_member(file, &at, &long_names, &found))
            {
                char wanted[PATH_MAX + 1100];
                snprintf(wanted, sizeof(wanted), "%s(%s)", archive_path, foreign_corpus_base_name(found.name));
                char* key = wanted;
                if (bsearch(&key, loaded->files + i, end - i, sizeof(char*), foreign_corpus_compare_text) != 0)
                {
                    char thin[2 * PATH_MAX];
                    snprintf(thin, sizeof(thin), "%.*s%s", found.name[0] == '/' ? 0 : (int)(foreign_corpus_base_name(archive_path) - archive_path), archive_path, found.name);
                    const String8 bytes = found.bytes.length != 0 ? found.bytes : foreign_corpus_map(thin);
                    foreign_corpus_check_object(&output, bytes, wanted, &result, quiet, arena);
                    foreign_corpus_unmap(found.bytes.length != 0 ? (String8){ 0 } : bytes);
                }
            }
            i = end > i ? end : i + 1;
        }
        foreign_corpus_unmap(file);
    }
    arena_pop_to(arena, mark);
    return result;
}

static void foreign_corpus_print_coverage(const ForeignCorpusCoverage* coverage, const char* linker)
{
    uint64_t checked = 0;
    for (uint32_t k = 0; k < FOREIGN_CORPUS_FIELDS; k += 1)
    {
        checked += coverage->kinds[k];
    }
    printf("    %s's contents: %" PRIu64 " of %" PRIu64 " sections and %" PRIu64 " of %" PRIu64 " fields checked, %" PRIu64 " wrong (", linker, coverage->checked_sections,
           coverage->sections, checked, coverage->fields, coverage->wrong);
    for (uint32_t k = 0; k < FOREIGN_CORPUS_FIELD_KINDS; k += 1)
    {
        printf("%s%s%s %" PRIu64, k == 0 ? "" : ", ", k == FOREIGN_CORPUS_FIELDS ? "skipped: " : "", foreign_corpus_field_names[k], coverage->kinds[k]);
    }
    printf(")\n");
}

// The contents of one linker's output: nothing wrong, and something checked, as a check without a field proves nothing.
static ForeignCorpusCoverage foreign_corpus_expect_contents(ForeignCorpus* corpus, const DynamicTestImage* image, const ForeignCorpusLoaded* loaded, const char* linker, const char* detail)
{
    const ForeignCorpusCoverage result = foreign_corpus_contents(image, loaded, false, corpus->arena);
    char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 128];
    snprintf(what, sizeof(what), "%s, by %s: %" PRIu64 " wrong, %" PRIu64 " sections checked", detail, linker, result.wrong, result.checked_sections);
    foreign_corpus_print_coverage(&result, linker);
    foreign_test_expect(&corpus->tally, result.wrong == 0 && result.checked_sections != 0, "the output's relocated fields reach what they should", what);
    return result;
}

// A wrong value in the first field checked of each kind, planted into a copy of an output: the check has to see it.
static void foreign_corpus_planted_contents(ForeignCorpus* corpus, String8 file, const ForeignCorpusLoaded* loaded, const ForeignCorpusCoverage* coverage, uint32_t needed,
                                            const char* detail)
{
    Arena* arena = corpus->arena;
    for (uint32_t kind = 0; kind < FOREIGN_CORPUS_FIELDS; kind += 1)
    {
        const uint64_t mark = arena->length;
        const uint64_t at = coverage->first[kind];
        char* copy = at != 0 ? arena_push(arena, file.length, 64) : 0;
        uint64_t wrong = 0;
        if (copy != 0)
        {
            memcpy(copy, file.pointer, file.length);
        }
        // The next slot may be of another name for the same address, as environ's is: then the one after it.
        for (uint32_t step = 0; copy != 0 && wrong == 0 && step < 4; step += 1)
        {
            uint32_t value = 0;
            memcpy(&value, copy + at, sizeof(value));
            value += 8;
            memcpy(copy + at, &value, sizeof(value));
            const DynamicTestImage changed = foreign_corpus_image((String8){ .pointer = copy, .length = file.length });
            wrong = foreign_corpus_contents(&changed, loaded, true, arena).wrong;
        }
        char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 128];
        snprintf(what, sizeof(what), "%s, planted in: %s, %" PRIu64 " wrong", detail, foreign_corpus_field_names[kind], wrong);
        foreign_test_expect(&corpus->tally, copy != 0 ? wrong != 0 : (needed >> kind & 1) == 0, "the contents check sees a field that reaches something else", what);
        arena_pop_to(arena, mark);
    }
}
