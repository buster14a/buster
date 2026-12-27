// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

//
// Why one linker's garbage collection keeps a definition that the other's drops, for test-foreign-corpus
// (foreign_corpus_compare_test.c includes this file). Both keep what they reach, and may reach different things for two reasons:
//
// - Several files have a COMDAT group or a weak definition, and each linker keeps a copy of its own. The copies may refer to
//   different definitions, or have different ones: a destructor's second name is only in the file that uses it.
// - GNU ld and lld keep a COMDAT group as a whole, and link-foreign, mold and wild each of its sections by itself.
//
// So a definition that one side has alone needs a chain back to one of these: a section that refers to it, whose own names this side
// has alone as well, and so on, up to a copy that refers to the last one, or has it, while another copy doesn't. The relocations of the
// input files say so (foreign_corpus_reached). Each step has to be seen in this side's output too: the reference at the place
// of the section that has it, a second name at the place of the first, and at the definition itself its file's bytes. So a name that
// a wrong linker writes at another definition has no chain, also where a file defines that name.
//
// A step that can't be seen, as from a section without a name, proves nothing: a definition that only such a one would explain has
// no reason, and fails the comparison.

// A definition that a chain needs, for one of the rows asked for: by its name's hash, or by a file and a local symbol there, with a key
// of the two.
typedef struct ForeignCorpusLink ForeignCorpusLink;
struct ForeignCorpusLink
{
    uint64_t key;
    uint64_t file;
    uint64_t symbol;
    uint32_t row;
    uint32_t step;
};

// How many files' copies of `twin` refer to a link's definition, or define it, the last of these files, and whether the output has
// one of them.
typedef struct ForeignCorpusTally ForeignCorpusTally;
struct ForeignCorpusTally
{
    uint64_t twin;
    uint64_t file;
    uint64_t link;
    uint64_t copies;
    bool defines;
    bool kept;
};

// A row's answer: how many steps its chain has, 1 for a definition that a copy itself refers to or has, or 0 for none. And whether it
// ends at a group that is kept as a whole.
typedef struct ForeignCorpusChain ForeignCorpusChain;
struct ForeignCorpusChain
{
    uint32_t step;
    bool whole;
    // The output has the definition's bytes where it has its name.
    bool placed;
};

enum
{
    FOREIGN_CORPUS_LINKS = 1 << 16,
    FOREIGN_CORPUS_TALLIES = 1 << 16,
    FOREIGN_CORPUS_STEPS = 16,
};

typedef struct ForeignCorpusOutput ForeignCorpusOutput;
static const ForeignCorpusOutput* foreign_corpus_indexed(const DynamicTestImage* image, Arena* arena);
static uint64_t foreign_corpus_count(const ForeignCorpusOutput* output, const char* name);
static bool foreign_corpus_has_second_name(const ForeignCorpusOutput* output, const ForeignCorpusObject* object, uint64_t first, uint64_t second);
static bool foreign_corpus_has_bytes(const ForeignCorpusOutput* output, const ForeignCorpusObject* object, String8 file, uint64_t symbol);
static bool foreign_corpus_has_reference(const ForeignCorpusOutput* output, const ForeignCorpusObject* object, String8 file, uint64_t section, const ForeignCorpusRela* entry, uint64_t defined);

typedef struct ForeignCorpusReach ForeignCorpusReach;
struct ForeignCorpusReach
{
    const ForeignCorpusCopies* copies;
    const ForeignCorpusOutput* output;
    // Whether this side's linker keeps a group as a whole.
    bool whole_groups;
    // The definitions asked for, by their names' hashes, and their answers.
    const uint64_t* rows;
    ForeignCorpusChain* chains;
    // The hashes of the names that this side has alone, in order.
    const uint64_t* alone;
    uint64_t alone_count;
    // The links, of which this round's are [first, end), in the order of their keys.
    ForeignCorpusLink* links;
    uint64_t first;
    uint64_t end;
    uint64_t count;
    ForeignCorpusTally* tallies;
    uint64_t tally_count;
    bool full;
};

// A link that a section of a file is or has the definition of, by its symbol there.
typedef struct ForeignCorpusLinkPlace ForeignCorpusLinkPlace;
struct ForeignCorpusLinkPlace
{
    uint64_t section;
    uint64_t symbol;
    uint64_t link;
};

// One loaded file in a round. By symbol: the first of this round's links with its name, or `end`. By section: its group's signature,
// or 0. And the links that its sections are or have.
typedef struct ForeignCorpusReachFile ForeignCorpusReachFile;
struct ForeignCorpusReachFile
{
    ForeignCorpusObject object;
    String8 bytes;
    uint64_t id;
    uint64_t* links;
    uint64_t* groups;
    ForeignCorpusLinkPlace* places;
    uint64_t place_count;
};

static int foreign_corpus_compare_links(const void* a, const void* b)
{
    const uint64_t left = ((const ForeignCorpusLink*)a)->key;
    const uint64_t right = ((const ForeignCorpusLink*)b)->key;
    return (left > right) - (left < right);
}

// This round's first link of a key, or `end`.
static uint64_t foreign_corpus_find_link(const ForeignCorpusReach* reach, uint64_t key)
{
    uint64_t begin = reach->first;
    uint64_t end = reach->end;
    while (begin < end)
    {
        const uint64_t middle = begin + (end - begin) / 2;
        const bool before = reach->links[middle].key < key;
        begin = before ? middle + 1 : begin;
        end = before ? end : middle;
    }
    return begin < reach->end && reach->links[begin].key == key ? begin : reach->end;
}

static void foreign_corpus_add_link(ForeignCorpusReach* reach, ForeignCorpusLink link)
{
    bool known = false;
    for (uint64_t i = 0; !known && i < reach->count; i += 1)
    {
        known = reach->links[i].key == link.key && reach->links[i].row == link.row;
    }
    reach->full = reach->full || (!known && reach->count == FOREIGN_CORPUS_LINKS);
    if (!known && !reach->full)
    {
        reach->links[reach->count] = link;
        reach->count += 1;
    }
}

static void foreign_corpus_add_place(ForeignCorpusReach* reach, ForeignCorpusReachFile* file, uint64_t symbol, uint64_t link)
{
    reach->full = reach->full || file->place_count == FOREIGN_CORPUS_LINKS;
    if (!reach->full)
    {
        file->places[file->place_count] = (ForeignCorpusLinkPlace){ .section = foreign_corpus_object_section(&file->object, symbol), .symbol = symbol, .link = link };
        file->place_count += 1;
    }
}

static void foreign_corpus_tally(ForeignCorpusReach* reach, uint64_t file, uint64_t twin, uint64_t link, bool defines, bool kept)
{
    uint64_t t = 0;
    while (t < reach->tally_count && !(reach->tallies[t].twin == twin && reach->tallies[t].link == link && reach->tallies[t].defines == defines))
    {
        t += 1;
    }
    reach->full = reach->full || t == FOREIGN_CORPUS_TALLIES;
    if (!reach->full)
    {
        if (t == reach->tally_count)
        {
            reach->tallies[t] = (ForeignCorpusTally){ .twin = twin, .link = link, .defines = defines };
            reach->tally_count += 1;
        }
        reach->tallies[t].copies += reach->tallies[t].file != file ? 1 : 0;
        reach->tallies[t].file = file;
        reach->tallies[t].kept = reach->tallies[t].kept || kept;
    }
}

// Whether a symbol names a section's place in a way that an output keeps.
static bool foreign_corpus_names_section(const ForeignCorpusObject* object, uint64_t symbol, uint64_t section)
{
    const uint8_t type = ELF64_ST_TYPE(object->symbols[symbol].st_info);
    const char* name = foreign_corpus_object_name(object, symbol);
    return foreign_corpus_object_section(object, symbol) == section && type != STT_SECTION && type != STT_FILE && name[0] != 0 && strncmp(name, ".L", 2) != 0;
}

// A section refers to a link's definition, or has it as another of its names. If several files have the section, by its group
// or a weak name, the copy is counted. A link by a reference makes the section a link too if this side has it alone, which its
// names say.
static void foreign_corpus_follow(ForeignCorpusReach* reach, const ForeignCorpusReachFile* file, uint64_t section, uint64_t link, bool defines, bool kept)
{
    const ForeignCorpusObject* object = &file->object;
    const ForeignCorpusLink from = reach->links[link];
    const uint64_t group = file->groups[section];
    if (group != 0 && foreign_corpus_is_among(reach->copies->twins.values, reach->copies->twins.count, group))
    {
        foreign_corpus_tally(reach, file->id, group, link, defines, kept);
    }
    bool alone = kept && !defines;
    uint64_t local = 0;
    for (uint32_t pass = 0; pass < 2; pass += 1)
    {
        for (uint64_t i = 1; i < object->symbol_count; i += 1)
        {
            const bool named = foreign_corpus_names_section(object, i, section);
            const uint64_t name = named ? foreign_corpus_name_hash(foreign_corpus_object_name(object, i)) : 0;
            if (named && pass == 0)
            {
                const bool weak = ELF64_ST_BIND(object->symbols[i].st_info) == STB_WEAK && name != from.key && name != group;
                if (weak && foreign_corpus_is_among(reach->copies->twins.values, reach->copies->twins.count, name))
                {
                    foreign_corpus_tally(reach, file->id, name, link, defines, kept);
                }
                alone = alone && foreign_corpus_is_among(reach->alone, reach->alone_count, name);
                local = i < object->first_global ? i : local;
            }
            else if (named && alone && i >= object->first_global)
            {
                foreign_corpus_add_link(reach, (ForeignCorpusLink){ .key = name, .row = from.row, .step = from.step + 1 });
            }
        }
    }
    if (alone && local != 0)
    {
        const uint64_t key = foreign_corpus_mix(foreign_corpus_mix(file->id, 0x5ec7104ull), local);
        foreign_corpus_add_link(reach, (ForeignCorpusLink){ .key = key, .file = file->id, .symbol = local, .row = from.row, .step = from.step + 1 });
    }
}

// A file defines a link by name: its section's other names lead on, and the other sections of its group do where that is
// kept as a whole. One of those that both outputs have is the chain's end.
static void foreign_corpus_define(ForeignCorpusReach* reach, const ForeignCorpusReachFile* file, uint64_t symbol, uint64_t link)
{
    const ForeignCorpusObject* object = &file->object;
    const ForeignCorpusLink from = reach->links[link];
    ForeignCorpusChain* chain = &reach->chains[from.row];
    const uint64_t section = foreign_corpus_object_section(object, symbol);
    const uint64_t group = file->groups[section];
    bool second = false;
    for (uint64_t i = 1; i < object->symbol_count; i += 1)
    {
        const uint64_t place = foreign_corpus_object_section(object, i);
        const bool same = i != symbol && place == section;
        const bool member = reach->whole_groups && group != 0 && place != section && file->groups[place] == group;
        if ((same || member) && foreign_corpus_names_section(object, i, place))
        {
            const char* name = foreign_corpus_object_name(object, i);
            const uint64_t hash = foreign_corpus_name_hash(name);
            const bool alone = foreign_corpus_is_among(reach->alone, reach->alone_count, hash);
            const bool there = same ? foreign_corpus_has_second_name(reach->output, object, symbol, i) : foreign_corpus_count(reach->output, name) != 0;
            second = second || (same && there);
            if (there && alone && i >= object->first_global)
            {
                foreign_corpus_add_link(reach, (ForeignCorpusLink){ .key = hash, .row = from.row, .step = from.step });
            }
            else if (there && !alone && member && chain->step == 0)
            {
                chain->step = from.step;
                chain->whole = true;
            }
        }
    }
    foreign_corpus_follow(reach, file, section, link, true, second);
    if (from.key == reach->rows[from.row] && !chain->placed)
    {
        chain->placed = foreign_corpus_has_bytes(reach->output, object, file->bytes, symbol);
    }
}

// Whether garbage collection follows a section's references: not those of the unwind tables, which are kept for what they describe.
static bool foreign_corpus_follows(const ForeignCorpusObject* object, uint64_t section)
{
    const ForeignCorpusSection* header = &object->sections[section];
    return (header->sh_flags & SHF_ALLOC) != 0 && header->sh_type != SHT_X86_64_UNWIND && header->sh_type != SHT_NOTE && strcmp(foreign_corpus_section_name(object, section), ".eh_frame") != 0;
}

static void foreign_corpus_reach_file(void* context, String8 bytes, const char* path)
{
    ForeignCorpusReach* reach = context;
    ForeignCorpusReachFile file = {
        .object = foreign_corpus_object(bytes),
        .bytes = bytes,
        .id = foreign_corpus_name_hash(path),
    };
    const ForeignCorpusObject* object = &file.object;
    file.links = calloc(object->symbol_count + 1, sizeof(uint64_t));
    file.groups = calloc(object->section_count + 1, sizeof(uint64_t));
    file.places = calloc(FOREIGN_CORPUS_LINKS, sizeof(ForeignCorpusLinkPlace));
    const bool ready = file.links != 0 && file.groups != 0 && file.places != 0;
    reach->full = reach->full || !ready;
    for (uint64_t s = 1; ready && s < object->section_count; s += 1)
    {
        const uint64_t signature = foreign_corpus_group(object, bytes, s);
        const ForeignCorpusWord* words = (const ForeignCorpusWord*)(const void*)(bytes.pointer + object->sections[s].sh_offset);
        for (uint64_t w = 1; signature != 0 && w < object->sections[s].sh_size / sizeof(Elf64_Word); w += 1)
        {
            file.groups[words[w] < object->section_count ? words[w] : 0] = signature;
        }
    }
    for (uint64_t i = 0; ready && i < object->symbol_count; i += 1)
    {
        const char* name = foreign_corpus_object_name(object, i);
        const uint64_t section = foreign_corpus_object_section(object, i);
        file.links[i] = i == 0 || name[0] == 0 ? reach->end : foreign_corpus_find_link(reach, foreign_corpus_name_hash(name));
        for (uint64_t link = file.links[i]; section != 0 && link < reach->end && reach->links[link].key == reach->links[file.links[i]].key; link += 1)
        {
            foreign_corpus_define(reach, &file, i, link);
            foreign_corpus_add_place(reach, &file, i, link);
        }
    }
    for (uint64_t link = reach->first; ready && link < reach->end; link += 1)
    {
        if (reach->links[link].symbol != 0 && reach->links[link].file == file.id)
        {
            foreign_corpus_add_place(reach, &file, reach->links[link].symbol, link);
        }
    }
    for (uint64_t s = 1; ready && s < object->section_count; s += 1)
    {
        const ForeignCorpusSection* section = &object->sections[s];
        const ForeignCorpusRela* entries = (const ForeignCorpusRela*)(const void*)(bytes.pointer + section->sh_offset);
        const bool wanted = section->sh_type == SHT_RELA && foreign_corpus_inside(bytes, section) && section->sh_info < object->section_count && foreign_corpus_follows(object, section->sh_info);
        for (uint64_t r = 0; wanted && r < section->sh_size / sizeof(Elf64_Rela); r += 1)
        {
            const uint64_t symbol = ELF64_R_SYM(entries[r].r_info);
            const uint64_t place = symbol < object->symbol_count ? foreign_corpus_object_section(object, symbol) : 0;
            // A section that refers to itself says nothing.
            const bool other = symbol < object->symbol_count && place != section->sh_info;
            if (other && symbol >= object->first_global)
            {
                const uint64_t first = file.links[symbol];
                const bool kept = first < reach->end && foreign_corpus_has_reference(reach->output, object, bytes, section->sh_info, &entries[r], symbol);
                for (uint64_t link = first; link < reach->end && reach->links[link].key == reach->links[first].key; link += 1)
                {
                    foreign_corpus_follow(reach, &file, section->sh_info, link, false, kept);
                }
            }
            // A section is kept as a whole, so a reference to a local symbol keeps every name of its section.
            for (uint64_t p = 0; other && symbol < object->first_global && p < file.place_count; p += 1)
            {
                if (file.places[p].section == place)
                {
                    foreign_corpus_follow(reach, &file, section->sh_info, file.places[p].link, false,
                                          foreign_corpus_has_reference(reach->output, object, bytes, section->sh_info, &entries[r], file.places[p].symbol));
                }
            }
        }
    }
    free(file.places);
    free(file.links);
    free(file.groups);
}

// The chains of `rows`, definitions that one side has alone, by the hashes of their names. `image` is that side's output, and `alone`
// has the hashes of all names that it has alone, in order.
static void foreign_corpus_reached(const ForeignCorpusCopies* copies, const ForeignCorpusLoaded* loaded, const DynamicTestImage* image, bool whole_groups, const uint64_t* rows,
                                   ForeignCorpusChain* chains, uint32_t count, const uint64_t* alone, uint64_t alone_count, Arena* arena)
{
    const uint64_t mark = arena->length;
    ForeignCorpusReach reach = {
        .copies = copies,
        .output = foreign_corpus_indexed(image, arena),
        .whole_groups = whole_groups,
        .rows = rows,
        .chains = chains,
        .alone = alone,
        .alone_count = alone_count,
        .links = calloc(FOREIGN_CORPUS_LINKS, sizeof(ForeignCorpusLink)),
        .tallies = calloc(FOREIGN_CORPUS_TALLIES, sizeof(ForeignCorpusTally)),
    };
    reach.full = reach.links == 0 || reach.tallies == 0 || reach.output == 0;
    for (uint32_t row = 0; row < count; row += 1)
    {
        chains[row] = (ForeignCorpusChain){ 0 };
        if (!reach.full)
        {
            foreign_corpus_add_link(&reach, (ForeignCorpusLink){ .key = rows[row], .row = row, .step = 1 });
        }
    }
    while (!reach.full && reach.end < reach.count && reach.links[reach.end].step <= FOREIGN_CORPUS_STEPS)
    {
        reach.first = reach.end;
        reach.end = reach.count;
        qsort(reach.links + reach.first, reach.end - reach.first, sizeof(ForeignCorpusLink), foreign_corpus_compare_links);
        reach.tally_count = 0;
        foreign_corpus_each_file(loaded, foreign_corpus_reach_file, &reach);
        for (uint64_t t = 0; t < reach.tally_count; t += 1)
        {
            const ForeignCorpusTally* tally = &reach.tallies[t];
            const uint64_t* twin = bsearch(&tally->twin, copies->twins.values, copies->twins.count, sizeof(uint64_t), foreign_corpus_compare_addresses);
            const ForeignCorpusLink* link = &reach.links[tally->link];
            const bool differ = twin != 0 && tally->copies < copies->twin_counts.values[twin - copies->twins.values];
            chains[link->row].step = differ && tally->kept && chains[link->row].step == 0 ? link->step : chains[link->row].step;
        }
        // A row whose chain has ended needs no more of it.
        uint64_t kept = reach.end;
        for (uint64_t i = reach.end; i < reach.count; i += 1)
        {
            reach.links[kept] = reach.links[i];
            kept += chains[reach.links[i].row].step == 0 ? 1 : 0;
        }
        reach.count = kept;
    }
    for (uint32_t row = 0; row < count; row += 1)
    {
        chains[row].step = reach.full || !chains[row].placed ? 0 : chains[row].step;
    }
    free(reach.links);
    free(reach.tallies);
    arena_pop_to(arena, mark);
}
