// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

//
// A look at an output's contents for test-foreign-corpus (tests/linker/corpus.c includes this file): whether the relocated
// fields hold what they should, for a part of them. It is a sample that catches wrong fields, not a second linker.
//
// It reads the input files that the link loaded, with a reader of its own (foreign_corpus_object), and takes the sections
// whose place in the output is sure: those that define a strong global function or object, outside COMDAT groups, whose name
// is once in the output's symbol table. There it checks:
//   - that every byte outside the relocated fields, and the instructions that a linker may rewrite with them, is the
//     input's;
//   - direct fields: a relative or an absolute one reaches its symbol, or the symbol's PLT stub;
//   - addresses of 64 bits: in place, or by the dynamic relocation there, whose type has to write that address;
//   - loads and calls through the GOT: the slot is the symbol's, or the instruction was rewritten to reach the symbol, in
//     one of the ways that keep its meaning (foreign_corpus_rewrite).
// It skips, and counts by reason, thread-local fields, those to sections whose place isn't sure (merged strings and
// constants among them), and those to names that are more than once in the output or have no definition there.

typedef enum ForeignCorpusField
{
    FOREIGN_CORPUS_FIELD_DIRECT,
    FOREIGN_CORPUS_FIELD_ADDRESS,
    FOREIGN_CORPUS_FIELD_SLOT,
    FOREIGN_CORPUS_FIELD_REWRITTEN,
    // In debug sections (tests/linker/corpus_debug.c): addresses, offsets into other debug sections, and into strings.
    FOREIGN_CORPUS_FIELD_DEBUG_ADDRESS,
    FOREIGN_CORPUS_FIELD_DEBUG_PLACE,
    FOREIGN_CORPUS_FIELD_DEBUG_STRING,
    FOREIGN_CORPUS_FIELDS,
    FOREIGN_CORPUS_FIELD_THREAD = FOREIGN_CORPUS_FIELDS,
    FOREIGN_CORPUS_FIELD_PLACELESS,
    FOREIGN_CORPUS_FIELD_NAME,
    FOREIGN_CORPUS_FIELD_OTHER,
    FOREIGN_CORPUS_FIELD_DEBUG_SKIPPED,
    FOREIGN_CORPUS_FIELD_KINDS,
} ForeignCorpusField;

static const char* const foreign_corpus_field_names[FOREIGN_CORPUS_FIELD_KINDS] = {
    "direct", "64-bit addresses", "GOT slots", "GOT loads and calls rewritten", "debug addresses", "debug offsets", "debug strings", "thread-local", "to sections without a sure place", "to names without one sure definition", "others", "debug fields",
};

enum
{
    FOREIGN_CORPUS_SKIPPED = 64,
};

// What a linker made of an instruction that uses a GOT slot, by the bytes before its field: nothing, or one that does the same
// without the slot.
typedef enum ForeignCorpusRewrite
{
    FOREIGN_CORPUS_REWRITE_NONE,
    // lea of the target, a call of it, or a jump there: the field is relative.
    FOREIGN_CORPUS_REWRITE_LEA,
    FOREIGN_CORPUS_REWRITE_CALL,
    FOREIGN_CORPUS_REWRITE_JUMP,
    // The target's address as the instruction's constant of 32 bits, extended with its sign or with zeros.
    FOREIGN_CORPUS_REWRITE_SIGNED,
    FOREIGN_CORPUS_REWRITE_UNSIGNED,
    // Another instruction: another register, operation or width.
    FOREIGN_CORPUS_REWRITE_WRONG,
    FOREIGN_CORPUS_REWRITES,
} ForeignCorpusRewrite;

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
    uint64_t debug_parts;
    uint64_t debug_fields;
    // The debug sections among those that the inputs have compressed, and the ones that can't be decompressed, which are wrong.
    uint64_t unpacked_parts;
    uint64_t packed;
    // Where the file has the value of the first field checked of each kind, for the planted faults, 0 for none.
    uint64_t first[FOREIGN_CORPUS_FIELDS];
    // And that of the first one of each kind in a debug section that an input has compressed.
    uint64_t unpacked_first[FOREIGN_CORPUS_FIELDS];
    // Where the file has the first fields of each skipped kind, whose faults the programs themselves have to notice.
    uint64_t skipped[FOREIGN_CORPUS_FIELD_KINDS][FOREIGN_CORPUS_SKIPPED];
    // Where the file has the first line table that stands alone, of an object without a .debug_info, 0 for none.
    uint64_t table;
    // And the first field behind an instruction rewritten in each way, and r_info of the first dynamic relocation that a checked
    // address or slot needs, without a symbol and with one.
    uint64_t rewritten[FOREIGN_CORPUS_REWRITES];
    uint64_t typed[2];
};

// A dynamic relocation of an output, by the place that it writes: its type and symbol, its addend, and where the file has
// that and r_info, 0 for one of .relr.dyn, which has none.
typedef struct ForeignCorpusPlaced ForeignCorpusPlaced;
struct ForeignCorpusPlaced
{
    uint64_t place;
    uint64_t addend;
    uint64_t file;
    uint64_t info;
    uint32_t type;
    uint32_t symbol;
};

// What the checks need of an output: its symbols by their names' hashes, with the first key of each value of the hashes'
// top bits, and its dynamic relocations by place.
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
    // The names that the link wraps, and whether the linker redirects an object's references to its own definitions too, as
    // lld does and GNU ld, mold and link-foreign don't.
    char* const* wraps;
    uint32_t wrap_count;
    bool wraps_defined;
    // What of the debug sections the link leaves out (ForeignCorpusLoaded).
    bool drops_debug;
    bool indexes_debug;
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
                .info = section->sh_offset + i * sizeof(Elf64_Rela) + offsetof(Elf64_Rela, r_info),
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

// How many symbols of a name the output has, and the first of them in `first`.
static uint64_t foreign_corpus_named(const ForeignCorpusOutput* output, const char* name, const Elf64_Sym** first)
{
    const uint64_t hash = foreign_corpus_name_hash(name);
    const uint64_t end = output->starts[(hash >> output->shift) + 1];
    uint64_t at = output->starts[hash >> output->shift];
    while (at < end && output->keys[at].hash < hash)
    {
        at += 1;
    }
    *first = at < end && output->keys[at].hash == hash ? &output->symbols.symbols[output->keys[at].row] : 0;
    uint64_t count = 0;
    while (at + count < end && output->keys[at + count].hash == hash)
    {
        count += 1;
    }
    return count;
}

static uint64_t foreign_corpus_count(const ForeignCorpusOutput* output, const char* name)
{
    const Elf64_Sym* first = 0;
    return foreign_corpus_named(output, name, &first);
}

// The output's symbol number `n` of a name, of which it has more.
static const Elf64_Sym* foreign_corpus_named_at(const ForeignCorpusOutput* output, const char* name, uint64_t n)
{
    const uint64_t hash = foreign_corpus_name_hash(name);
    uint64_t at = output->starts[hash >> output->shift];
    while (output->keys[at].hash < hash)
    {
        at += 1;
    }
    return &output->symbols.symbols[output->keys[at + n].row];
}

// The output's only symbol of a name, or 0 where it has none or several.
static const Elf64_Sym* foreign_corpus_only(const ForeignCorpusOutput* output, const char* name)
{
    const Elf64_Sym* first = 0;
    return foreign_corpus_named(output, name, &first) == 1 ? first : 0;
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
    // Whether its address is a number, which doesn't move with the output.
    bool fixed;
    // Why a field to it is skipped, or FOREIGN_CORPUS_FIELDS for one that is checked.
    ForeignCorpusField skipped;
};

// What an object's reference to `name` refers to where the link wraps names: __wrap_NAME for one that is wrapped, NAME for
// its __real_NAME, and itself for every other.
static const char* foreign_corpus_reference(const ForeignCorpusOutput* output, const char* name, Arena* arena)
{
    const char* result = name;
    for (uint32_t w = 0; w < output->wrap_count; w += 1)
    {
        if (strcmp(output->wraps[w], name) == 0)
        {
            const uint64_t size = strlen(name) + sizeof("__wrap_");
            char* wrapped = arena_push(arena, size, 1);
            snprintf(wrapped, wrapped != 0 ? size : 0, "__wrap_%s", name);
            result = wrapped != 0 ? wrapped : name;
        }
        else if (strncmp(name, "__real_", 7) == 0 && strcmp(output->wraps[w], name + 7) == 0)
        {
            result = name + 7;
        }
    }
    return result;
}

// Who reads a pointer: code or data as it is, a load from the GOT, or a PLT stub's jump.
typedef enum ForeignCorpusReader
{
    FOREIGN_CORPUS_READER_DATA,
    FOREIGN_CORPUS_READER_GOT,
    FOREIGN_CORPUS_READER_STUB,
} ForeignCorpusReader;

// Whether a dynamic relocation makes the 8 bytes that it writes the target's address before `reader` reads them. The loader may
// leave a JUMP_SLOT until its stub is called: until then the slot has the stub's own address, which no other reader may see.
// Without a symbol only RELATIVE writes the output's own address: IRELATIVE calls it, and stores what that returns.
static bool foreign_corpus_writes_address(uint32_t type, bool symbolic, ForeignCorpusReader reader)
{
    return symbolic ? type == R_X86_64_64 || (type == R_X86_64_GLOB_DAT && reader != FOREIGN_CORPUS_READER_DATA) || (type == R_X86_64_JUMP_SLOT && reader == FOREIGN_CORPUS_READER_STUB) :
                      type == R_X86_64_RELATIVE;
}

// Whether the bytes of an output have a target's final address without a relocation: always in an executable at a fixed address,
// and elsewhere only for an absolute one.
static bool foreign_corpus_settled(const ForeignCorpusOutput* output, const ForeignCorpusTarget* target)
{
    return output->image->header->e_type == ET_EXEC || target->fixed;
}

// Whether a pointer that the loader or the linker writes at `place` is the target's: by the relocation there, by its type and the
// target's name or its address, which another name for it may have too, or by the bytes. The value's place in the file goes
// to `file`.
static bool foreign_corpus_points(const ForeignCorpusOutput* output, uint64_t place, const ForeignCorpusTarget* target, int64_t addend, ForeignCorpusReader reader, uint64_t* file)
{
    const DynamicTestImage* image = output->image;
    const ForeignCorpusPlaced* placed = foreign_corpus_placed_at(output, place);
    const uint8_t* bytes = foreign_corpus_at(image, place, 8);
    const uint64_t wanted = target->address + (uint64_t)addend;
    const bool written = placed != 0 && foreign_corpus_writes_address(placed->type, placed->symbol != 0, reader);
    bool result = false;
    if (placed != 0 && placed->symbol != 0)
    {
        *file = placed->file;
        const Elf64_Sym* symbol = &output->dynamic.symbols[placed->symbol];
        const bool alias = target->known && symbol->st_shndx != SHN_UNDEF && symbol->st_value == target->address;
        result = written && (alias || strcmp(foreign_corpus_symbol_name(image, &output->dynamic, placed->symbol), target->name) == 0) && placed->addend == (uint64_t)addend;
    }
    else if (placed != 0)
    {
        *file = placed->file;
        result = written && target->known && !target->fixed && placed->addend == wanted;
    }
    else if (bytes != 0)
    {
        *file = (uint64_t)(bytes - (const uint8_t*)image->file.pointer);
        result = target->known && foreign_corpus_settled(output, target) && (uint64_t)foreign_corpus_signed(bytes, 8) == wanted;
    }
    return result;
}

// Whether code or data that takes `address` for the target reaches it: directly, or through a PLT stub, whose jmp is
// among its first bytes. mold's stubs have a number before it, whose bytes may look like a jmp too.
static bool foreign_corpus_reaches(const ForeignCorpusOutput* output, uint64_t address, const ForeignCorpusTarget* target)
{
    bool result = target->known && address == target->address;
    const Elf64_Shdr* section = result ? 0 : foreign_corpus_section_at(output->image, address);
    const bool stubs = section != 0 && (section->sh_flags & SHF_EXECINSTR) != 0 && strstr(output->image->names + section->sh_name, "plt") != 0;
    const uint64_t left = stubs ? section->sh_addr + section->sh_size - address : 0;
    const uint64_t size = left < 16 ? left : 16;
    const uint8_t* bytes = stubs ? foreign_corpus_at(output->image, address, size) : 0;
    for (uint32_t k = 0; bytes != 0 && !result && k + 6 <= size; k += 1)
    {
        const bool jumps = bytes[k] == 0xff && bytes[k + 1] == 0x25;
        uint64_t file = 0;
        result = jumps && foreign_corpus_points(output, address + k + 6 + (uint64_t)foreign_corpus_signed(bytes + k + 2, 4), target, 0, FOREIGN_CORPUS_READER_STUB, &file);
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
    ForeignCorpusRewrite rewrite;
    ForeignCorpusTarget target;
};

// Whether an instruction with a GOT slot by a field at `offset` has a REX prefix. R_X86_64_REX_GOTPCRELX says so, and
// R_X86_64_GOTPCREL, which wild and bald rewrite too, leaves it to the bytes. Without one the byte in front of the opcode is the
// instruction's before, often of a relocated field of its own.
static bool foreign_corpus_prefixed(uint32_t type, const uint8_t* input, uint64_t offset)
{
    return offset >= 3 && (type == R_X86_64_REX_GOTPCRELX || (type == R_X86_64_GOTPCREL && (input[offset - 3] & 0xf0) == 0x40));
}

// What the output has for an instruction that uses a GOT slot by a field at `offset`, from the input's bytes. The psABI (B.2)
// has the forms: the slot's operand is ModRM's rm, by RIP, and a constant's instruction has the register there instead, so that
// the prefix's bit for it moves as well.
static ForeignCorpusRewrite foreign_corpus_rewrite(uint32_t type, const uint8_t* input, const uint8_t* output, uint64_t offset)
{
    ForeignCorpusRewrite result = FOREIGN_CORPUS_REWRITE_NONE;
    if (offset >= 2)
    {
        const uint8_t* in = input + offset;
        const uint8_t* out = output + offset;
        const uint8_t opcode = in[-2];
        const uint8_t modrm = in[-1];
        const uint8_t made = out[-2];
        const bool prefixed = foreign_corpus_prefixed(type, input, offset);
        const uint8_t before = prefixed ? in[-3] : 0;
        const uint8_t after = prefixed ? out[-3] : 0;
        const bool wide = (before & 0x08) != 0;
        const uint8_t moved = prefixed ? (uint8_t)(0x40 | (before & 0x08) | (before & 0x04) >> 2) : 0;
        const uint8_t reg = (uint8_t)(0xc0 | (modrm & 0x38) >> 3);
        const bool load = opcode == 0x8b;
        const bool test = opcode == 0x85;
        const bool binary = (opcode & 0xc7) == 0x03;
        // A prefix without an effect or a nop fills the byte that is left, before the call or the jump or behind it.
        const bool filled = made == 0x67 || made == 0x40 || made == 0x90;
        const bool by_rip = (modrm & 0xc7) == 0x05 && (load || test || binary);
        // mov, test, and add, or, adc, sbb, and, sub, xor and cmp with a constant.
        const bool constant = by_rip && ((load && made == 0xc7 && out[-1] == reg) || (test && made == 0xf7 && out[-1] == reg) || (binary && made == 0x81 && out[-1] == (reg | (opcode & 0x38))));
        result = after == before && made == opcode && out[-1] == modrm                                                                  ? FOREIGN_CORPUS_REWRITE_NONE :
                 after == before && load && by_rip && made == 0x8d && out[-1] == modrm                                                  ? FOREIGN_CORPUS_REWRITE_LEA :
                 after == before && opcode == 0xff && modrm == 0x15 && filled && out[-1] == 0xe8                                        ? FOREIGN_CORPUS_REWRITE_CALL :
                 after == before && opcode == 0xff && modrm == 0x25 && filled && out[-1] == 0xe9                                        ? FOREIGN_CORPUS_REWRITE_CALL :
                 after == before && opcode == 0xff && modrm == 0x15 && made == 0xe8 && out[3] == 0x90                                   ? FOREIGN_CORPUS_REWRITE_JUMP :
                 after == before && opcode == 0xff && modrm == 0x25 && made == 0xe9 && out[3] == 0x90                                   ? FOREIGN_CORPUS_REWRITE_JUMP :
                 constant && after == moved                                                                                            ? (wide ? FOREIGN_CORPUS_REWRITE_SIGNED : FOREIGN_CORPUS_REWRITE_UNSIGNED) :
                 // A constant of 32 bits clears the register's upper half, which is the same as a load of an address below 4 GiB.
                 constant && load && wide && after == (moved & ~0x08)                                                                  ? FOREIGN_CORPUS_REWRITE_UNSIGNED :
                                                                                                                                         FOREIGN_CORPUS_REWRITE_WRONG;
    }
    return result;
}

// A load or a call through the GOT: the field reaches the target's slot, or the instruction was rewritten and reaches the
// target itself.
static bool foreign_corpus_check_got(const ForeignCorpusOutput* output, const ForeignCorpusChecked* field, ForeignCorpusField* kind, uint64_t* file)
{
    const uint8_t* at = field->output + field->offset;
    const int64_t value = foreign_corpus_signed(at, 4);
    const uint64_t relative = field->address + (uint64_t)value - (uint64_t)field->addend;
    bool result = false;
    *kind = field->rewrite != FOREIGN_CORPUS_REWRITE_NONE ? FOREIGN_CORPUS_FIELD_REWRITTEN : FOREIGN_CORPUS_FIELD_SLOT;
    *file = (uint64_t)(at - (const uint8_t*)output->image->file.pointer);
    switch (field->rewrite)
    {
        case FOREIGN_CORPUS_REWRITE_NONE:
        {
            uint64_t slot = 0;
            result = foreign_corpus_in_got(output->image, relative) && foreign_corpus_points(output, relative, &field->target, 0, FOREIGN_CORPUS_READER_GOT, &slot);
            break;
        }
        case FOREIGN_CORPUS_REWRITE_LEA:
            result = field->target.known && relative == field->target.address && (!field->target.fixed || output->image->header->e_type == ET_EXEC);
            break;
        case FOREIGN_CORPUS_REWRITE_CALL: result = foreign_corpus_reaches(output, relative, &field->target); break;
        case FOREIGN_CORPUS_REWRITE_JUMP:
            // jmp *slot(%rip) became jmp target and a byte more, or a call did so: the field begins a byte earlier.
            *file -= 1;
            result = foreign_corpus_reaches(output, field->address + 3 + (uint64_t)foreign_corpus_signed(at - 1, 4), &field->target);
            break;
        case FOREIGN_CORPUS_REWRITE_SIGNED:
            result = field->target.known && foreign_corpus_settled(output, &field->target) && (uint64_t)value == field->target.address;
            break;
        case FOREIGN_CORPUS_REWRITE_UNSIGNED:
            result = field->target.known && foreign_corpus_settled(output, &field->target) && (uint32_t)value == field->target.address;
            break;
        case FOREIGN_CORPUS_REWRITE_WRONG:
        case FOREIGN_CORPUS_REWRITES: break;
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
            *right = foreign_corpus_points(output, field->address, &field->target, field->addend, FOREIGN_CORPUS_READER_DATA, file) ||
                     (foreign_corpus_placed_at(output, field->address) == 0 && foreign_corpus_settled(output, &field->target) && foreign_corpus_reaches(output, (uint64_t)value - (uint64_t)field->addend, &field->target));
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

// The field of a section's relocation, where the output has the section at `base`, by its bytes there. Only code has instructions, also
// behind an R_X86_64_GOTPCREL, which doesn't say that its may be rewritten.
static ForeignCorpusChecked foreign_corpus_field_at(const ForeignCorpusSection* section, const uint8_t* input, const uint8_t* actual, uint64_t base, const ForeignCorpusRela* entry, ForeignCorpusTarget target)
{
    const uint32_t type = ELF64_R_TYPE(entry->r_info);
    const bool got = type == R_X86_64_GOTPCRELX || type == R_X86_64_REX_GOTPCRELX || type == R_X86_64_GOTPCREL;
    const bool instruction = got && (section->sh_flags & SHF_EXECINSTR) != 0 && entry->r_offset + 4 <= section->sh_size;
    return (ForeignCorpusChecked){
        .input = input,
        .output = actual,
        .size = section->sh_size,
        .offset = entry->r_offset,
        .address = base + entry->r_offset,
        .addend = entry->r_addend,
        .type = type,
        .rewrite = instruction ? foreign_corpus_rewrite(type, input, actual, entry->r_offset) : FOREIGN_CORPUS_REWRITE_NONE,
        .target = target,
    };
}

// Which of a section's bytes a field may change, from `first` to before `last`: its own, and those of an instruction that was
// rewritten, which foreign_corpus_rewrite has compared. Returns whether the section has all of the field.
static bool foreign_corpus_field_bytes(const ForeignCorpusChecked* field, uint64_t* first, uint64_t* last)
{
    uint32_t before = 0;
    const uint32_t type = field->type;
    const uint32_t thread = foreign_corpus_thread_bytes(type, &before);
    const uint64_t begin = thread != 0 ? before : field->rewrite == FOREIGN_CORPUS_REWRITE_NONE ? 0 : foreign_corpus_prefixed(type, field->input, field->offset) ? 3 : 2;
    const uint64_t width = thread != 0 ? thread : type == R_X86_64_64 || type == R_X86_64_PC64 || type == R_X86_64_SIZE64 ? 8 : 4;
    *first = field->offset > begin ? field->offset - begin : 0;
    *last = field->offset + width < field->size ? field->offset + width : field->size;
    return field->offset <= field->size && width <= field->size - field->offset;
}

// An output's symbols and dynamic relocations, for foreign_corpus_has_reference, or 0 if they can't be read.
static const ForeignCorpusOutput* foreign_corpus_indexed(const DynamicTestImage* image, Arena* arena)
{
    ForeignCorpusOutput* result = BUSTER_ARENA_PUSH_ARRAY(arena, ForeignCorpusOutput, 1);
    if (result != 0)
    {
        *result = foreign_corpus_output(image, arena);
    }
    return result != 0 && result->ready ? result : 0;
}

// Where the output has a section of a loaded file, by a name that both have once, or 0 for one without such a name.
static uint64_t foreign_corpus_section_base(const ForeignCorpusOutput* output, const ForeignCorpusObject* object, uint64_t section)
{
    uint64_t result = 0;
    for (uint64_t i = 1; result == 0 && i < object->symbol_count; i += 1)
    {
        const uint8_t type = ELF64_ST_TYPE(object->symbols[i].st_info);
        const bool named = foreign_corpus_object_section(object, i) == section && type != STT_SECTION && type != STT_FILE && type != STT_TLS && object->symbols[i].st_name != 0;
        const Elf64_Sym* only = named ? foreign_corpus_only(output, foreign_corpus_object_name(object, i)) : 0;
        result = only != 0 && only->st_shndx != SHN_UNDEF && only->st_shndx != SHN_ABS ? only->st_value - object->symbols[i].st_value : 0;
    }
    return result;
}

// Whether the output has two names of one section of a loaded file as far from each other as the file has them.
static bool foreign_corpus_has_second_name(const ForeignCorpusOutput* output, const ForeignCorpusObject* object, uint64_t first, uint64_t second)
{
    const Elf64_Sym* one = foreign_corpus_only(output, foreign_corpus_object_name(object, first));
    const Elf64_Sym* other = foreign_corpus_only(output, foreign_corpus_object_name(object, second));
    return one != 0 && other != 0 && one != other && one->st_shndx == other->st_shndx &&
           one->st_value - object->symbols[first].st_value == other->st_value - object->symbols[second].st_value;
}

// Whether the output has a loaded file's definition at one of the places where it has its name: the same bytes but for those that a
// relocated field may change, no instruction that the input's can't become, and no field that reaches another symbol, where its
// name says which one. The output needn't have the rest of the section, so the definition is checked as a section of its own, and
// a field that goes over its end is wrong.
static bool foreign_corpus_has_bytes(const ForeignCorpusOutput* output, const ForeignCorpusObject* object, String8 file, uint64_t symbol)
{
    const uint64_t place = foreign_corpus_object_section(object, symbol);
    const char* name = foreign_corpus_object_name(object, symbol);
    const uint64_t begin = object->symbols[symbol].st_value;
    const uint64_t size = object->symbols[symbol].st_size;
    ForeignCorpusSection section = object->sections[place];
    const bool empty = section.sh_type == SHT_NOBITS || size == 0;
    const bool inside = !empty && foreign_corpus_inside(file, &section) && begin <= section.sh_size && size <= section.sh_size - begin;
    const uint8_t* input = inside ? (const uint8_t*)file.pointer + section.sh_offset + begin : 0;
    uint8_t* expected = inside ? malloc(size) : 0;
    section.sh_size = size;
    const Elf64_Sym* named = 0;
    const uint64_t count = foreign_corpus_named(output, name, &named);
    bool result = false;
    for (uint64_t n = 0; !result && n < count; n += 1)
    {
        const Elf64_Sym* found = foreign_corpus_named_at(output, name, n);
        const uint8_t* actual = found->st_size == size && expected != 0 ? foreign_corpus_at(output->image, found->st_value, size) : 0;
        result = found->st_size == size && (empty || actual != 0);
        if (actual != 0)
        {
            memcpy(expected, input, size);
        }
        for (uint64_t s = 1; result && actual != 0 && s < object->section_count; s += 1)
        {
            const ForeignCorpusSection* relocations = &object->sections[s];
            const ForeignCorpusRela* entries = (const ForeignCorpusRela*)(const void*)(file.pointer + relocations->sh_offset);
            const bool own = relocations->sh_type == SHT_RELA && relocations->sh_info == place && foreign_corpus_inside(file, relocations);
            for (uint64_t r = 0; result && own && r < relocations->sh_size / sizeof(Elf64_Rela); r += 1)
            {
                const uint64_t target = ELF64_R_SYM(entries[r].r_info);
                const char* target_name = target < object->symbol_count ? foreign_corpus_object_name(object, target) : "";
                const Elf64_Sym* only = target >= object->first_global && target < object->symbol_count ? foreign_corpus_only(output, target_name) : 0;
                const bool defined = only != 0 && only->st_shndx != SHN_UNDEF && ELF64_ST_TYPE(only->st_info) != STT_GNU_IFUNC && ELF64_ST_TYPE(only->st_info) != STT_TLS;
                if (ELF64_R_TYPE(entries[r].r_info) != R_X86_64_NONE && entries[r].r_offset >= begin && entries[r].r_offset - begin < size)
                {
                    const ForeignCorpusTarget wanted = {
                        .name = target_name,
                        .address = defined ? only->st_value : 0,
                        .known = defined,
                        .fixed = defined && only->st_shndx == SHN_ABS,
                        .skipped = defined ? FOREIGN_CORPUS_FIELDS : FOREIGN_CORPUS_FIELD_NAME,
                    };
                    ForeignCorpusRela entry = entries[r];
                    entry.r_offset -= begin;
                    const ForeignCorpusChecked field = foreign_corpus_field_at(&section, input, actual, found->st_value, &entry, wanted);
                    uint64_t first = 0;
                    uint64_t last = 0;
                    bool right = foreign_corpus_field_bytes(&field, &first, &last);
                    uint64_t at = 0;
                    const ForeignCorpusField kind = right ? foreign_corpus_check_field(output, &field, &right, &at) : FOREIGN_CORPUS_FIELDS;
                    result = right && (field.rewrite != FOREIGN_CORPUS_REWRITE_WRONG || kind == FOREIGN_CORPUS_FIELD_THREAD);
                    memcpy(expected + first, actual + first, last - first);
                }
            }
        }
        result = result && (actual == 0 || memcmp(expected, actual, size) == 0);
    }
    free(expected);
    return result;
}

// Whether the output shows the reference of a loaded file's relocation, `entry` of `section`, to a definition: the section has a name
// that places it, and the field there reaches one of the places with the definition's name. `defined` is the definition's symbol in
// the file, which the relocation's own symbol shares its section with, or that symbol itself for one of another file. A
// reference that can't be seen doesn't count: one of a section without such a name, or of a type that isn't checked.
static bool foreign_corpus_has_reference(const ForeignCorpusOutput* output, const ForeignCorpusObject* object, String8 file, uint64_t section, const ForeignCorpusRela* entry, uint64_t defined)
{
    const ForeignCorpusSection* header = &object->sections[section];
    const ForeignCorpusSymbol* symbol = &object->symbols[ELF64_R_SYM(entry->r_info)];
    const uint64_t base = foreign_corpus_section_base(output, object, section);
    const uint8_t* actual = base != 0 && foreign_corpus_inside(file, header) && header->sh_type != SHT_NOBITS ? foreign_corpus_at(output->image, base, header->sh_size) : 0;
    const uint8_t* input = (const uint8_t*)file.pointer + header->sh_offset;
    const char* name = foreign_corpus_object_name(object, defined);
    const Elf64_Sym* named = 0;
    const uint64_t count = actual != 0 && entry->r_offset + 4 <= header->sh_size ? foreign_corpus_named(output, name, &named) : 0;
    bool result = false;
    for (uint64_t n = 0; !result && n < count; n += 1)
    {
        const Elf64_Sym* found = foreign_corpus_named_at(output, name, n);
        const ForeignCorpusTarget target = {
            .name = foreign_corpus_object_name(object, ELF64_R_SYM(entry->r_info)),
            .address = found->st_value - object->symbols[defined].st_value + symbol->st_value,
            .known = found->st_shndx != SHN_UNDEF,
            .fixed = found->st_shndx == SHN_ABS,
            .skipped = FOREIGN_CORPUS_FIELDS,
        };
        const ForeignCorpusChecked field = foreign_corpus_field_at(header, input, actual, base, entry, target);
        bool right = true;
        uint64_t at = 0;
        const ForeignCorpusField kind = foreign_corpus_check_field(output, &field, &right, &at);
        result = target.known && kind < FOREIGN_CORPUS_FIELDS && right && field.rewrite != FOREIGN_CORPUS_REWRITE_WRONG;
    }
    return result;
}

#include <tests/linker/corpus_debug.c>

// Checks the sections of one loaded file against the output.
static void foreign_corpus_check_object(const ForeignCorpusOutput* output, ForeignCorpusDebug* debug, String8 file, const char* path, ForeignCorpusCoverage* coverage, bool quiet, Arena* arena)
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
        const char* own_name = foreign_corpus_object_name(&object, i);
        const char* name = symbol->st_shndx == SHN_UNDEF || output->wraps_defined ? foreign_corpus_reference(output, own_name, arena) : own_name;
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
            target.fixed = defined && only->st_shndx == SHN_ABS;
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
                    const ForeignCorpusChecked field = foreign_corpus_field_at(section, input, actual, bases[s], &entries[r], targets[symbol]);
                    const ForeignCorpusRewrite rewrite = field.rewrite;
                    bool right = true;
                    uint64_t at = 0;
                    const ForeignCorpusField kind = foreign_corpus_check_field(output, &field, &right, &at);
                    if (kind >= FOREIGN_CORPUS_FIELDS && coverage->kinds[kind] < FOREIGN_CORPUS_SKIPPED)
                    {
                        coverage->skipped[kind][coverage->kinds[kind]] = (uint64_t)((const char*)actual + offset - image->file.pointer);
                    }
                    // An instruction has to be one that the input's may become, also where its field's target isn't known.
                    // __tls_get_addr's call is rewritten with the thread-local sequence that it ends.
                    right = right && (rewrite != FOREIGN_CORPUS_REWRITE_WRONG || kind == FOREIGN_CORPUS_FIELD_THREAD);
                    coverage->kinds[kind] += 1;
                    if (kind < FOREIGN_CORPUS_FIELDS && coverage->first[kind] == 0)
                    {
                        coverage->first[kind] = at;
                    }
                    if (right && kind == FOREIGN_CORPUS_FIELD_REWRITTEN && coverage->rewritten[rewrite] == 0)
                    {
                        coverage->rewritten[rewrite] = (uint64_t)((const char*)actual + offset - image->file.pointer);
                    }
                    if (right && (kind == FOREIGN_CORPUS_FIELD_ADDRESS || kind == FOREIGN_CORPUS_FIELD_SLOT))
                    {
                        const uint64_t slot = field.address + (uint64_t)foreign_corpus_signed(actual + offset, 4) - (uint64_t)field.addend;
                        const ForeignCorpusPlaced* placed = foreign_corpus_placed_at(output, kind == FOREIGN_CORPUS_FIELD_SLOT ? slot : field.address);
                        uint64_t* typed = placed != 0 && placed->info != 0 ? &coverage->typed[placed->symbol != 0] : 0;
                        if (typed != 0 && *typed == 0)
                        {
                            *typed = placed->info;
                        }
                    }
                    coverage->wrong += right ? 0 : 1;
                    if (!right && !quiet && coverage->wrong <= 8)
                    {
                        printf("    %s: %s+%#" PRIx64 " %s %s%+" PRId64 " (relocation type %u, at %#" PRIx64 ")\n", path, foreign_corpus_section_name(&object, s), offset,
                               rewrite == FOREIGN_CORPUS_REWRITE_WRONG ? "has another instruction for" : "doesn't reach", targets[symbol].name[0] != 0 ? targets[symbol].name : "a local symbol",
                               field.addend, type, field.address);
                        for (uint32_t side = 0; rewrite == FOREIGN_CORPUS_REWRITE_WRONG && side < 2; side += 1)
                        {
                            const uint8_t* bytes = (side == 0 ? input : actual) + offset;
                            printf("      %s %02x %02x %02x, and %02x behind them\n", side == 0 ? "from" : "to", offset >= 3 ? bytes[-3] : 0, bytes[-2], bytes[-1], bytes[3]);
                        }
                    }
                    uint64_t first = 0;
                    uint64_t last = 0;
                    foreign_corpus_field_bytes(&field, &first, &last);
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
    bool live = false;
    for (uint64_t s = 1; ready && !live && s < object.section_count; s += 1)
    {
        live = bases[s] != 0;
    }
    if (ready)
    {
        foreign_corpus_check_debug(output, debug, &object, path, live, targets, coverage, quiet, arena);
    }
    arena_pop_to(arena, mark);
}

typedef struct ForeignCorpusContentsPass ForeignCorpusContentsPass;
struct ForeignCorpusContentsPass
{
    const ForeignCorpusOutput* output;
    ForeignCorpusDebug* debug;
    ForeignCorpusCoverage* coverage;
    bool quiet;
    Arena* arena;
};

static void foreign_corpus_contents_file(void* context, String8 file, const char* path)
{
    const ForeignCorpusContentsPass* pass = context;
    const uint64_t mark = pass->arena->length;
    const ForeignCorpusUnpacked unpacked = foreign_corpus_unpack(file, pass->arena);
    pass->debug->packed = unpacked.packed;
    foreign_corpus_check_object(pass->output, pass->debug, unpacked.file, path, pass->coverage, pass->quiet, pass->arena);
    pass->debug->packed = 0;
    arena_pop_to(pass->arena, mark);
}

// Checks an output against the files in `loaded` (foreign_corpus_loaded). The fields that are wrong are counted, and the
// first ones printed unless `quiet`.
static ForeignCorpusCoverage foreign_corpus_contents(const DynamicTestImage* image, const ForeignCorpusLoaded* loaded, bool quiet, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignCorpusCoverage result = { 0 };
    ForeignCorpusOutput output = foreign_corpus_output(image, arena);
    output.wraps = loaded->wraps;
    output.wrap_count = loaded->wrap_count;
    output.wraps_defined = loaded->wraps_defined;
    output.drops_debug = loaded->drops_debug;
    output.indexes_debug = loaded->indexes_debug;
    ForeignCorpusDebug debug = output.ready ? foreign_corpus_debug(image) : (ForeignCorpusDebug){ 0 };
    ForeignCorpusContentsPass pass = { .output = &output, .debug = &debug, .coverage = &result, .quiet = quiet, .arena = arena };
    if (output.ready)
    {
        foreign_corpus_each_file(loaded, foreign_corpus_contents_file, &pass);
        foreign_corpus_check_debug_rest(&debug, &result, quiet);
    }
    arena_pop_to(arena, mark);
    return result;
}

// Prints what was checked, and returns how many fields that are.
static uint64_t foreign_corpus_print_coverage(const ForeignCorpusCoverage* coverage, const char* linker)
{
    uint64_t checked = 0;
    for (uint32_t k = 0; k < FOREIGN_CORPUS_FIELDS; k += 1)
    {
        const bool loaded = k != FOREIGN_CORPUS_FIELD_DEBUG_ADDRESS && k != FOREIGN_CORPUS_FIELD_DEBUG_PLACE && k != FOREIGN_CORPUS_FIELD_DEBUG_STRING;
        checked += loaded ? coverage->kinds[k] : 0;
    }
    printf("    %s's contents: %" PRIu64 " of %" PRIu64 " sections and %" PRIu64 " of %" PRIu64 " fields checked, %" PRIu64 " wrong (", linker, coverage->checked_sections,
           coverage->sections, checked, coverage->fields, coverage->wrong);
    if (coverage->debug_parts != 0)
    {
        printf("%" PRIu64 " debug sections with %" PRIu64 " fields, ", coverage->debug_parts, coverage->debug_fields);
    }
    for (uint32_t k = 0; k < FOREIGN_CORPUS_FIELD_KINDS; k += 1)
    {
        printf("%s%s%s %" PRIu64, k == 0 ? "" : ", ", k == FOREIGN_CORPUS_FIELDS ? "skipped: " : "", foreign_corpus_field_names[k], coverage->kinds[k]);
    }
    printf(")\n");
    if (coverage->unpacked_parts != 0)
    {
        printf("    %s's debug sections: %" PRIu64 " of the %" PRIu64 " are compressed in the inputs\n", linker, coverage->unpacked_parts, coverage->debug_parts);
    }
    if (checked == 0)
    {
        printf("    %s's contents: no relocated field was checked, so nothing is known about its relocations\n", linker);
    }
    return checked;
}

// The section header of a name in a copy of an output, or 0.
static Elf64_Shdr* foreign_corpus_changed_section(const DynamicTestImage* image, const char* name)
{
    Elf64_Shdr* result = 0;
    for (uint32_t s = 1; result == 0 && s < image->header->e_shnum; s += 1)
    {
        result = strcmp(image->names + image->section_headers[s].sh_name, name) == 0 ? (Elf64_Shdr*)(uintptr_t)&image->section_headers[s] : 0;
    }
    return result;
}

#include <tests/linker/corpus_names.c>

// The contents of one linker's output: nothing wrong, and a field checked where the files have any, as a check without one
// proves nothing.
static ForeignCorpusCoverage foreign_corpus_expect_contents(ForeignCorpus* corpus, const DynamicTestImage* image, const ForeignCorpusLoaded* loaded, const char* linker, const char* detail)
{
    const ForeignCorpusCoverage result = foreign_corpus_contents(image, loaded, false, corpus->arena);
    char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 128];
    const uint64_t checked = foreign_corpus_print_coverage(&result, linker);
    snprintf(what, sizeof(what), "%s, by %s: %" PRIu64 " wrong, %" PRIu64 " sections and %" PRIu64 " fields checked", detail, linker, result.wrong, result.checked_sections, checked);
    foreign_test_expect(&corpus->tally, result.wrong == 0 && result.checked_sections != 0 && (checked != 0 || result.fields == 0), "the output's relocated fields reach what they should", what);
    foreign_corpus_expect_names(corpus, image, loaded, linker, detail);
    return result;
}

// The bytes that linkers make of each instruction with a GOT slot, and what a wrong linker could: each output is a linker's own
// where the check says so, for t@GOTPCREL(%rip), and the same with one part changed elsewhere.
static void foreign_corpus_rewrite_test(ForeignCorpus* corpus)
{
    static const struct
    {
        const char* name;
        uint32_t type;
        ForeignCorpusRewrite expected;
        uint8_t input[3];
        // The byte before the opcode, the two behind it, and the field's last, which only a jump's nop is.
        uint8_t output[4];
    } cases[] = {
        { "mov to rax, kept", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_NONE, { 0x48, 0x8b, 0x05 }, { 0x48, 0x8b, 0x05 } },
        { "mov to rax, lea (GNU ld, lld, mold)", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_LEA, { 0x48, 0x8b, 0x05 }, { 0x48, 0x8d, 0x05 } },
        { "mov to rax, lea of rcx", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x48, 0x8b, 0x05 }, { 0x48, 0x8d, 0x0d } },
        { "mov to r9, lea (GNU ld, lld, mold)", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_LEA, { 0x4c, 0x8b, 0x0d }, { 0x4c, 0x8d, 0x0d } },
        { "mov to r9, lea of rcx", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x4c, 0x8b, 0x0d }, { 0x48, 0x8d, 0x0d } },
        { "mov to r9, lea of ecx", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x4c, 0x8b, 0x0d }, { 0x44, 0x8d, 0x0d } },
        { "mov to r9 by GOTPCREL, lea (GNU ld, wild)", R_X86_64_GOTPCREL, FOREIGN_CORPUS_REWRITE_LEA, { 0x4c, 0x8b, 0x0d }, { 0x4c, 0x8d, 0x0d } },
        { "mov to ecx, lea (GNU ld, lld)", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_LEA, { 0x90, 0x8b, 0x0d }, { 0x90, 0x8d, 0x0d } },
        { "mov to rax, lea with another operand", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x48, 0x8b, 0x05 }, { 0x48, 0x8d, 0x04 } },
        { "mov to rax, constant (GNU ld, wild)", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_SIGNED, { 0x48, 0x8b, 0x05 }, { 0x48, 0xc7, 0xc0 } },
        { "mov to rax, constant without the width", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_UNSIGNED, { 0x48, 0x8b, 0x05 }, { 0x40, 0xc7, 0xc0 } },
        { "mov to r9, constant (GNU ld, wild)", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_SIGNED, { 0x4c, 0x8b, 0x0d }, { 0x49, 0xc7, 0xc1 } },
        { "mov to r9, constant to rcx", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x4c, 0x8b, 0x0d }, { 0x48, 0xc7, 0xc1 } },
        { "mov to r9, constant with the prefix kept", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x4c, 0x8b, 0x0d }, { 0x4c, 0xc7, 0xc1 } },
        { "mov to ecx, constant (GNU ld, wild)", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_UNSIGNED, { 0x90, 0x8b, 0x0d }, { 0x90, 0xc7, 0xc1 } },
        { "mov to r10d, constant (GNU ld)", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_UNSIGNED, { 0x44, 0x8b, 0x15 }, { 0x41, 0xc7, 0xc2 } },
        { "test of r11, constant (GNU ld, lld)", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_SIGNED, { 0x4c, 0x85, 0x1d }, { 0x49, 0xf7, 0xc3 } },
        { "test of r11, constant without the width", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x4c, 0x85, 0x1d }, { 0x41, 0xf7, 0xc3 } },
        { "test of ebx, constant (GNU ld)", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_UNSIGNED, { 0x90, 0x85, 0x1d }, { 0x90, 0xf7, 0xc3 } },
        { "add to rsi, constant (GNU ld, lld)", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_SIGNED, { 0x48, 0x03, 0x35 }, { 0x48, 0x81, 0xc6 } },
        { "sub from r12, constant (GNU ld, lld, wild)", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_SIGNED, { 0x4c, 0x2b, 0x25 }, { 0x49, 0x81, 0xec } },
        { "sub from r12, constant compared", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x4c, 0x2b, 0x25 }, { 0x49, 0x81, 0xfc } },
        { "cmp with r8, constant (GNU ld, lld, wild)", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_SIGNED, { 0x4c, 0x3b, 0x05 }, { 0x49, 0x81, 0xf8 } },
        { "xor of edi, constant (GNU ld)", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_UNSIGNED, { 0x90, 0x33, 0x3d }, { 0x90, 0x81, 0xf7 } },
        { "and of r13d, constant (GNU ld, lld)", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_UNSIGNED, { 0x44, 0x23, 0x2d }, { 0x41, 0x81, 0xe5 } },
        { "and of r13d, lea", R_X86_64_REX_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x44, 0x23, 0x2d }, { 0x44, 0x8d, 0x2d } },
        { "call, direct (GNU ld, lld, wild)", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_CALL, { 0x90, 0xff, 0x15 }, { 0x90, 0x67, 0xe8 } },
        { "call, direct (mold)", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_CALL, { 0x90, 0xff, 0x15 }, { 0x90, 0x40, 0xe8 } },
        { "call, direct behind a nop (mold 2.30, GNU ld with -z call-nop=prefix-0x90)", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_CALL, { 0x90, 0xff, 0x15 }, { 0x90, 0x90, 0xe8 } },
        { "call, direct before a nop (GNU ld with -z call-nop=suffix-nop)", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_JUMP, { 0x90, 0xff, 0x15 }, { 0x90, 0xe8, 0x0e, 0x90 } },
        { "call, direct without the nop", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x90, 0xff, 0x15 }, { 0x90, 0xe8, 0x0e, 0x00 } },
        { "call, a jump", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x90, 0xff, 0x15 }, { 0x90, 0x67, 0xe9 } },
        { "call, direct with an operand's prefix", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x90, 0xff, 0x15 }, { 0x90, 0x66, 0xe8 } },
        { "jmp, direct with a nop (GNU ld, lld, wild)", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_JUMP, { 0x90, 0xff, 0x25 }, { 0x90, 0xe9, 0x0e, 0x90 } },
        { "jmp, direct without the nop", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x90, 0xff, 0x25 }, { 0x90, 0xe9, 0x0e, 0x00 } },
        { "jmp, direct (mold)", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_CALL, { 0x90, 0xff, 0x25 }, { 0x90, 0x40, 0xe9 } },
        { "jmp, a call", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x90, 0xff, 0x25 }, { 0x90, 0x40, 0xe8 } },
        { "push, kept", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_NONE, { 0x00, 0xff, 0x35 }, { 0x07, 0xff, 0x35 } },
        { "push, a jump", R_X86_64_GOTPCRELX, FOREIGN_CORPUS_REWRITE_WRONG, { 0x00, 0xff, 0x35 }, { 0x07, 0x40, 0xe9 } },
    };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        uint8_t output[7] = { 0 };
        memcpy(output, cases[c].output, 3);
        output[6] = cases[c].output[3];
        uint8_t input[7] = { 0 };
        memcpy(input, cases[c].input, 3);
        foreign_test_expect(&corpus->tally, foreign_corpus_rewrite(cases[c].type, input, output, 3) == cases[c].expected, "an instruction with a GOT slot is rewritten so", cases[c].name);
    }
}

// A wrong value in the first field checked of each kind, planted into a copy of an output: the check has to see it. So it does in
// the first of each kind that a compressed section of an input has. `needed` has the kinds that have to be there, a bit each, and
// `needed_unpacked` those that have to be in such a section.
static void foreign_corpus_planted_contents(ForeignCorpus* corpus, String8 file, const ForeignCorpusLoaded* loaded, const ForeignCorpusCoverage* coverage, uint32_t needed,
                                            uint32_t needed_unpacked, const char* detail)
{
    Arena* arena = corpus->arena;
    for (uint32_t f = 0; f < 2 * FOREIGN_CORPUS_FIELDS; f += 1)
    {
        const uint64_t mark = arena->length;
        const uint32_t kind = f % FOREIGN_CORPUS_FIELDS;
        const bool unpacked = f >= FOREIGN_CORPUS_FIELDS;
        const uint64_t at = unpacked ? coverage->unpacked_first[kind] : coverage->first[kind];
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
        snprintf(what, sizeof(what), "%s, planted in: %s%s, %" PRIu64 " wrong", detail, foreign_corpus_field_names[kind], unpacked ? " of a compressed section" : "", wrong);
        if (copy != 0 || !unpacked || (needed_unpacked >> kind & 1) != 0)
        {
            foreign_test_expect(&corpus->tally, copy != 0 ? wrong != 0 : ((unpacked ? needed_unpacked : needed) >> kind & 1) == 0, "the contents check sees a field that reaches something else", what);
        }
        arena_pop_to(arena, mark);
    }
    // One part of an instruction that was rewritten, or a dynamic relocation's type, with every address as it was.
    const struct
    {
        const char* name;
        uint64_t place;
        int32_t behind;
        uint8_t bits;
    } parts[FOREIGN_CORPUS_PARTS] = {
        [FOREIGN_CORPUS_PART_REGISTER] = { "a rewritten load's register", coverage->rewritten[FOREIGN_CORPUS_REWRITE_LEA], -1, 0x08 },
        [FOREIGN_CORPUS_PART_CALL] = { "a rewritten call's prefix", coverage->rewritten[FOREIGN_CORPUS_REWRITE_CALL], -2, 0x01 },
        [FOREIGN_CORPUS_PART_BEFORE] = { "the byte in front of a rewritten call", coverage->rewritten[FOREIGN_CORPUS_REWRITE_CALL], -3, 0x01 },
        // RELATIVE becomes IRELATIVE. A type with a symbol gets another bit, with which none of the three writes an address.
        [FOREIGN_CORPUS_PART_RELATIVE] = { "the type of a dynamic relocation without a symbol", coverage->typed[0], 0, R_X86_64_RELATIVE ^ R_X86_64_IRELATIVE },
        [FOREIGN_CORPUS_PART_SYMBOLIC] = { "the type of a dynamic relocation with a symbol", coverage->typed[1], 0, 0x20 },
    };
    for (uint32_t part = 0; part < FOREIGN_CORPUS_PARTS; part += 1)
    {
        const uint64_t mark = arena->length;
        char* copy = parts[part].place != 0 ? arena_push(arena, file.length, 64) : 0;
        if (copy != 0)
        {
            memcpy(copy, file.pointer, file.length);
            copy[parts[part].place + (uint64_t)(int64_t)parts[part].behind] ^= (char)parts[part].bits;
            const DynamicTestImage changed = foreign_corpus_image((String8){ .pointer = copy, .length = file.length });
            const uint64_t wrong = foreign_corpus_contents(&changed, loaded, true, arena).wrong;
            char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 128];
            snprintf(what, sizeof(what), "%s, planted in: %s, %" PRIu64 " wrong", detail, parts[part].name, wrong);
            foreign_test_expect(&corpus->tally, wrong != 0, "the contents check sees another operation at the same address", what);
            corpus->parts[part] += 1;
        }
        arena_pop_to(arena, mark);
    }
    // And another version in a line table that stands alone: nothing else in the file refers to that.
    const uint64_t mark = arena->length;
    char* copy = coverage->table != 0 ? arena_push(arena, file.length, 64) : 0;
    if (copy != 0)
    {
        memcpy(copy, file.pointer, file.length);
        copy[coverage->table + 4] ^= 1;
        const DynamicTestImage changed = foreign_corpus_image((String8){ .pointer = copy, .length = file.length });
        foreign_test_expect(&corpus->tally, foreign_corpus_contents(&changed, loaded, true, arena).wrong != 0, "the contents check sees a changed line table of a file of data alone", detail);
        corpus->tables += 1;
    }
    arena_pop_to(arena, mark);
}

#define BUSTER_FOREIGN_CORPUS_DEBUG_CASES 6

// Cuts .debug_aranges after each of its sets in turn, with that one 32 bytes shorter and the section's end the file's: its object's
// part would go over that. The copies are allocations of their exact size, so that ASan sees a read behind them.
static void foreign_corpus_planted_sets(ForeignCorpus* corpus, String8 file, const ForeignCorpusLoaded* loaded, const char* detail)
{
    const uint32_t cut = 32;
    const DynamicTestImage whole = foreign_corpus_image(file);
    const Elf64_Shdr* sets = foreign_corpus_changed_section(&whole, ".debug_aranges");
    const uint8_t* bytes = sets != 0 ? dynamic_test_bytes(&whole, sets) : 0;
    uint64_t size = 0;
    for (uint64_t at = 0; bytes != 0 && at < sets->sh_size; at += size)
    {
        size = foreign_corpus_debug_unit_size(bytes, sets->sh_size, at);
        char* copy = size > cut + 12 ? malloc(file.length + at + size - cut) : 0;
        if (copy != 0)
        {
            uint32_t length = 0;
            memcpy(copy, file.pointer, file.length);
            memcpy(copy + file.length, bytes, at + size - cut);
            memcpy(&length, bytes + at, sizeof(length));
            length -= cut;
            memcpy(copy + file.length + at, &length, sizeof(length));
            const DynamicTestImage changed = foreign_corpus_image((String8){ .pointer = copy, .length = file.length + at + size - cut });
            Elf64_Shdr* moved = foreign_corpus_changed_section(&changed, ".debug_aranges");
            moved->sh_offset = file.length;
            moved->sh_size = at + size - cut;
            const uint64_t wrong = foreign_corpus_contents(&changed, loaded, true, corpus->arena).wrong;
            char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 128];
            snprintf(what, sizeof(what), "%s, cut in the set at %#" PRIx64 ": %" PRIu64 " wrong", detail, at, wrong);
            foreign_test_expect(&corpus->tally, wrong != 0, "the contents check sees a set that is cut off at the end of the file", what);
            corpus->cut_sets += 1;
        }
        free(copy);
        size = size != 0 ? size : sets->sh_size - at;
    }
}

// Two objects that have no .debug_info: one with a .debug_frame, which has to be there, and one with a .debug_ranges, which nothing
// refers to. Where that is can't be said, which is no less wrong than a missing one.
static void foreign_corpus_lone_sections(ForeignCorpus* corpus)
{
    static const struct
    {
        const char* name;
        const char* text;
        // The section that is left out of the output, or 0.
        const char* left;
        bool wrong;
    } cases[] = {
        { "a .debug_frame alone", ".cfi_sections .debug_frame\n.cfi_startproc\nret\n.cfi_endproc\n.size _start,.-_start\n", 0, false },
        { "a .debug_frame alone, left out", ".cfi_sections .debug_frame\n.cfi_startproc\nret\n.cfi_endproc\n.size _start,.-_start\n", ".debug_frame", true },
        { "a .debug_ranges alone", "ret\n.size _start,.-_start\n.section .debug_ranges,\"\",@progbits\n.long 7, 8, 9, 10\n", 0, true },
        { "a .debug_ranges alone, left out", "ret\n.size _start,.-_start\n.section .debug_ranges,\"\",@progbits\n.long 7, 8, 9, 10\n", ".debug_ranges", true },
    };
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        const uint64_t mark = corpus->arena->length;
        char source[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
        char object[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
        char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
        char log[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
        char text[512];
        snprintf(source, sizeof(source), "%s/lone.s", corpus->directory);
        snprintf(object, sizeof(object), "%s/lone.o", corpus->directory);
        snprintf(output, sizeof(output), "%s/lone", corpus->directory);
        snprintf(log, sizeof(log), "%s/lone.err", corpus->directory);
        snprintf(text, sizeof(text), ".text\n.globl _start\n.type _start,@function\n_start:\n%s.section .note.GNU-stack,\"\",@progbits\n", cases[c].text);
        char* assemble[] = { (char*)BUSTER_TEST_CC, (char*)"-c", source, (char*)"-o", object, 0 };
        char* arguments[] = { (char*)"/proc/self/exe", (char*)"link-foreign", (char*)"-static", object, (char*)"-o", output, 0 };
        const bool made = foreign_test_write(source, text, strlen(text)) && test_run(assemble, "/dev/null", log) == 0 && test_run(arguments, "/dev/null", log) == 0;
        const String8 file = made ? foreign_test_read(corpus->arena, output) : (String8){ 0 };
        const DynamicTestImage image = foreign_corpus_image(file);
        Elf64_Shdr* section = image.valid && cases[c].left != 0 ? foreign_corpus_changed_section(&image, cases[c].left) : 0;
        if (section != 0)
        {
            section->sh_name = 0;
        }
        char* files[] = { object };
        const ForeignCorpusLoaded loaded = { .files = files, .count = 1 };
        const uint64_t wrong = image.valid ? foreign_corpus_contents(&image, &loaded, true, corpus->arena).wrong : 0;
        char what[128];
        snprintf(what, sizeof(what), "%s: %" PRIu64 " wrong", cases[c].name, wrong);
        foreign_test_expect(&corpus->tally, image.valid && (section != 0) == (cases[c].left != 0) && (wrong != 0) == cases[c].wrong, "an object without a .debug_info has to have its debug sections there", what);
        arena_pop_to(corpus->arena, mark);
    }
}

// Leaves whole debug sections out of an output with debug information, one alone by its name and all of them, and adds one that no
// input has. The contents check has to see each.
static void foreign_corpus_planted_debug(ForeignCorpus* corpus, String8 file, const ForeignCorpusLoaded* loaded, const char* detail)
{
    static const struct
    {
        const char* name;
        const char* left; // the section that is left out, "" for every one, or 0
        bool extra;
    } cases[BUSTER_FOREIGN_CORPUS_DEBUG_CASES] = {
        { "without its .debug_info", ".debug_info", false },
        { "without its .debug_line", ".debug_line", false },
        { "without its .debug_abbrev", ".debug_abbrev", false },
        { "without its .debug_aranges", ".debug_aranges", false },
        { "without any debug section", "", false },
        { "with a debug section that no input has", 0, true },
    };
    const DynamicTestImage whole = foreign_corpus_image(file);
    for (uint32_t c = 0; c < BUSTER_ARRAY_LENGTH(cases); c += 1)
    {
        const bool all = cases[c].left != 0 && cases[c].left[0] == 0;
        const bool planted = cases[c].extra || all || foreign_corpus_changed_section(&whole, cases[c].left) != 0;
        const uint64_t headers = (uint64_t)whole.header->e_shnum * sizeof(Elf64_Shdr);
        const uint64_t end = (file.length + 7) & ~7ull;
        const uint64_t length = cases[c].extra ? end + headers + sizeof(Elf64_Shdr) : file.length;
        char* copy = planted ? calloc(length, 1) : 0;
        if (copy != 0)
        {
            memcpy(copy, file.pointer, file.length);
            if (cases[c].extra)
            {
                // A table of section headers at the end, with one more: the file's first bytes, by the name of another section.
                Elf64_Ehdr* header = (Elf64_Ehdr*)(void*)copy;
                const Elf64_Shdr more = {
                    .sh_name = foreign_corpus_changed_section(&whole, ".debug_abbrev")->sh_name,
                    .sh_type = SHT_PROGBITS,
                    .sh_size = 16,
                    .sh_addralign = 1,
                };
                memcpy(copy + end, whole.section_headers, headers);
                memcpy(copy + end + headers, &more, sizeof(more));
                header->e_shoff = end;
                header->e_shnum += 1;
            }
            const DynamicTestImage changed = foreign_corpus_image((String8){ .pointer = copy, .length = length });
            for (uint32_t s = 1; cases[c].left != 0 && s < changed.header->e_shnum; s += 1)
            {
                Elf64_Shdr* header = (Elf64_Shdr*)(uintptr_t)&changed.section_headers[s];
                const char* name = changed.names + header->sh_name;
                header->sh_name = strncmp(name, ".debug_", 7) == 0 && (all || strcmp(name, cases[c].left) == 0) ? 0 : header->sh_name;
            }
            const uint64_t wrong = foreign_corpus_contents(&changed, loaded, true, corpus->arena).wrong;
            char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 128];
            snprintf(what, sizeof(what), "%s %s: %" PRIu64 " wrong", detail, cases[c].name, wrong);
            foreign_test_expect(&corpus->tally, changed.valid && wrong != 0, "the contents check sees debug sections that are missing, or no input's", what);
            corpus->debug_cases |= 1u << c;
        }
        free(copy);
    }
}

// The k-th section of a name, or 0 if there are no more.
static uint64_t foreign_corpus_section_of_name(const ForeignCorpusObject* object, const char* name, uint64_t k)
{
    uint64_t result = 0;
    uint64_t seen = 0;
    for (uint64_t s = 1; result == 0 && s < object->section_count; s += 1)
    {
        const bool named = strcmp(foreign_corpus_section_name(object, s), name) == 0;
        result = named && seen == k ? s : 0;
        seen += named ? 1 : 0;
    }
    return result;
}

typedef struct ForeignCorpusUnpackedPass ForeignCorpusUnpackedPass;
struct ForeignCorpusUnpackedPass
{
    ForeignCorpus* corpus;
    const char* base;
    const char* detail;
    // The sections that were compared, and the first loose object with a compressed .debug_info.
    uint64_t sections;
    char object[BUSTER_FOREIGN_TEST_PATH_BYTES + 32];
};

// One loaded file's sections as foreign_corpus_unpack decompresses them, against those that objcopy makes of the same file. The
// decoders are link-foreign's, and an oracle that shares its subject's mistakes sees none of them.
static void foreign_corpus_unpacked_file(void* context, String8 file, const char* path)
{
    ForeignCorpusUnpackedPass* pass = context;
    Arena* arena = pass->corpus->arena;
    const uint64_t mark = arena->length;
    const ForeignCorpusUnpacked unpacked = foreign_corpus_unpack(file, arena);
    const ForeignCorpusObject object = foreign_corpus_object(unpacked.file);
    if (unpacked.packed != 0)
    {
        char input[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        char output[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        char log[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
        snprintf(input, sizeof(input), "%s/packed.o", pass->base);
        snprintf(output, sizeof(output), "%s/plain.o", pass->base);
        snprintf(log, sizeof(log), "%s/objcopy", pass->base);
        char* decompress[] = { (char*)"objcopy", (char*)"--decompress-debug-sections", input, output, 0 };
        const bool made = foreign_test_write(input, file.pointer, file.length) && test_run(decompress, "/dev/null", log) == 0;
        const ForeignCorpusObject plain = foreign_corpus_object(made ? foreign_test_read(arena, output) : (String8){ 0 });
        foreign_test_expect(&pass->corpus->tally, plain.section_count != 0, "objcopy decompresses an input's debug sections", path);
        for (uint64_t s = 1; plain.section_count != 0 && s < object.section_count; s += 1)
        {
            const char* name = foreign_corpus_section_name(&object, s);
            uint64_t before = 0;
            for (uint64_t b = 1; unpacked.packed[s] != 0 && b < s; b += 1)
            {
                before += strcmp(foreign_corpus_section_name(&object, b), name) == 0 ? 1 : 0;
            }
            const uint64_t twin = unpacked.packed[s] != 0 ? foreign_corpus_section_of_name(&plain, name, before) : 0;
            const ForeignCorpusSection* ours = &object.sections[s];
            const ForeignCorpusSection* theirs = &plain.sections[twin];
            const bool same = twin != 0 && foreign_corpus_inside(plain.file, theirs) && ours->sh_size == theirs->sh_size && ours->sh_flags == theirs->sh_flags && ours->sh_addralign == theirs->sh_addralign &&
                              memcmp(object.file.pointer + ours->sh_offset, plain.file.pointer + theirs->sh_offset, ours->sh_size) == 0;
            if (unpacked.packed[s] != 0)
            {
                char what[2 * PATH_MAX];
                snprintf(what, sizeof(what), "%s: %s of %s", pass->detail, name, path);
                foreign_test_expect(&pass->corpus->tally, same, "a compressed section is decompressed as objcopy does it", what);
                pass->sections += 1;
            }
            if (unpacked.packed[s] != 0 && strcmp(name, ".debug_info") == 0 && pass->object[0] == 0 && strchr(path, '(') == 0)
            {
                snprintf(pass->object, sizeof(pass->object), "%s", path);
            }
        }
    }
    arena_pop_to(arena, mark);
}

// A program whose inputs have compressed debug sections: they are decompressed right, and an input whose .debug_info is damaged,
// in place of the one that was linked, is wrong.
static void foreign_corpus_planted_packed(ForeignCorpus* corpus, String8 file, const ForeignCorpusLoaded* loaded, const char* base, const char* detail)
{
    enum
    {
        STREAM,
        TYPE,
        LONGER,
        SHORTER,
        CUT,
        BEHIND,
        OVER,
        HUGE_SIZE,
        NO_ROOM,
        DAMAGES,
    };
    static const char* const names[DAMAGES] = {
        [STREAM] = "a byte in the middle of its stream",
        [TYPE] = "an unknown type of compression",
        [LONGER] = "a size one byte longer than the stream's",
        [SHORTER] = "a size one byte shorter than the stream's",
        [CUT] = "a section shorter than its header",
        [BEHIND] = "a section that begins behind the file's end",
        [OVER] = "a section that ends behind the file's end",
        [HUGE_SIZE] = "a size that no section has",
        [NO_ROOM] = "a size that the arena has no room for",
    };
    Arena* arena = corpus->arena;
    const uint64_t mark = arena->length;
    ForeignCorpusUnpackedPass pass = { .corpus = corpus, .base = base, .detail = detail };
    foreign_corpus_each_file(loaded, foreign_corpus_unpacked_file, &pass);
    foreign_test_expect(&corpus->tally, pass.sections != 0 && pass.object[0] != 0, "a program compiled with -gz has compressed debug sections", detail);
    char damaged[BUSTER_FOREIGN_TEST_PATH_BYTES + 64];
    snprintf(damaged, sizeof(damaged), "%s/damaged.o", base);
    char** files = BUSTER_ARENA_PUSH_ARRAY(arena, char*, loaded->count + 1);
    const String8 good = files != 0 && pass.object[0] != 0 ? foreign_test_read(arena, pass.object) : (String8){ 0 };
    const DynamicTestImage image = foreign_corpus_image(file);
    ForeignCorpusLoaded changed = *loaded;
    changed.files = files;
    for (uint64_t i = 0; good.pointer != 0 && i < loaded->count; i += 1)
    {
        files[i] = strcmp(loaded->files[i], pass.object) == 0 ? damaged : loaded->files[i];
    }
    // The last one is the object as it is, by the name of the damaged ones.
    for (uint32_t d = 0; good.pointer != 0 && d <= DAMAGES; d += 1)
    {
        const uint64_t copy_mark = arena->length;
        char* copy = arena_push(arena, good.length, 64);
        if (copy != 0)
        {
            memcpy(copy, good.pointer, good.length);
        }
        const ForeignCorpusObject object = foreign_corpus_object((String8){ .pointer = copy, .length = copy != 0 ? good.length : 0 });
        const uint64_t info = foreign_corpus_section_of_name(&object, ".debug_info", 0);
        ForeignCorpusSection* section = info != 0 && info < object.section_count ? (ForeignCorpusSection*)(uintptr_t)&object.sections[info] : 0;
        Elf64_Chdr compression = { 0 };
        const bool ready = copy != 0 && section != 0 && section->sh_size > sizeof(compression) + 16;
        if (ready)
        {
            char* start = copy + section->sh_offset;
            memcpy(&compression, start, sizeof(compression));
            compression.ch_type = d == TYPE ? 0x7f : compression.ch_type;
            compression.ch_size += d == LONGER ? 1 : 0;
            compression.ch_size -= d == SHORTER ? 1 : 0;
            compression.ch_size = d == HUGE_SIZE ? UINT64_MAX : compression.ch_size;
            compression.ch_size = d == NO_ROOM ? 1ull << 40 : compression.ch_size;
            memcpy(start, &compression, sizeof(compression));
            start[sizeof(compression) + (section->sh_size - sizeof(compression)) / 2] ^= (char)(d == STREAM ? 0xff : 0);
            section->sh_size = d == CUT ? sizeof(compression) - 1 : section->sh_size;
            section->sh_offset = d == BEHIND ? good.length + 4096 : section->sh_offset;
            section->sh_size = d == OVER ? good.length : section->sh_size;
        }
        // Without room for one, none of the object's is decompressed.
        uint64_t compressed = 0;
        for (uint64_t s = 1; s < object.section_count; s += 1)
        {
            compressed += (object.sections[s].sh_flags & SHF_COMPRESSED) != 0 ? 1 : 0;
        }
        const uint64_t left = d == NO_ROOM ? compressed : 1;
        const bool written = ready && foreign_test_write(damaged, copy, good.length);
        const ForeignCorpusCoverage coverage = written ? foreign_corpus_contents(&image, &changed, true, arena) : (ForeignCorpusCoverage){ 0 };
        char what[BUSTER_FOREIGN_TEST_PATH_BYTES + 160];
        snprintf(what, sizeof(what), "%s, %s: %" PRIu64 " wrong, %" PRIu64 " not decompressed", detail, d < DAMAGES ? names[d] : "as it is", coverage.wrong, coverage.packed);
        // A zstd frame needs no checksum, so another byte in its stream may only give other contents.
        const bool seen = d == DAMAGES ? coverage.wrong == 0 : coverage.wrong != 0 && (d == STREAM || coverage.packed == left);
        foreign_test_expect(&corpus->tally, written && seen, "the contents check sees a damaged compressed section of an input, and nothing in a good one", what);
        arena_pop_to(arena, copy_mark);
    }
    arena_pop_to(arena, mark);
}
