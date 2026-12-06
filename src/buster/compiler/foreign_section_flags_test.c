// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original ELF fixtures for SHF_EXCLUDE and the explicit SHF_LINK_ORDER boundary. Excluded definitions must disappear
// without losing their archive-selection position or binding. The same objects go through both resolver
// paths, every test lane count, static/shared conversion and the conversion used before section GC.

static const char* const foreign_section_flags_test_sources[] = {
    "fsec_start",
    "fsec_provider",
    "fsec_replacement",
    "fsec_need",
    "fsec_order",
    "fsec_excluded_order",
    "fsec_nonalloc",
    "fsec_note",
    "fsec_weak",
    "fsec_weak_ref",
    "fsec_discarded_ref",
};

typedef struct ForeignSectionFlagsTestCase ForeignSectionFlagsTestCase;
struct ForeignSectionFlagsTestCase
{
    const char* name;
    const char* inputs[4];
    uint32_t count;
    uint32_t objects;
    uint8_t oracle_failures;
    bool replacement;
    bool undefined;
    bool link_order;
    bool weak;
};

static const ForeignSectionFlagsTestCase foreign_section_flags_test_cases[] = {
    {
        .name = "direct exclusion",
        .inputs = { "fsec_start.o", "fsec_provider.o", "fsec_replacement.a" },
        .count = 3,
        .objects = 3,
    },
    {
        .name = "regular member exclusion",
        .inputs = { "fsec_start.o", "fsec_provider.a", "fsec_replacement.a" },
        .count = 3,
        .objects = 3,
    },
    {
        .name = "thin member exclusion",
        .inputs = { "fsec_start.o", "fsec_provider_thin.a", "fsec_replacement.a" },
        .count = 3,
        .objects = 3,
    },
    {
        .name = "live definition replaces excluded one",
        .inputs = { "fsec_start.o", "fsec_provider.o", "fsec_replacement.o" },
        .count = 3,
        .objects = 4,
        .replacement = true,
    },
    {
        .name = "live reference to excluded definition",
        .inputs = { "fsec_start.o", "fsec_need.o" },
        .count = 2,
        .objects = 3,
        .undefined = true,
        .oracle_failures = 3,
    },
    {
        .name = "live reference finds direct replacement",
        .inputs = { "fsec_start.o", "fsec_need.o", "fsec_replacement.o" },
        .count = 3,
        .objects = 4,
        .replacement = true,
        .oracle_failures = 2,
    },
    {
        .name = "excluded definition blocks replacement archive",
        .inputs = { "fsec_start.o", "fsec_need.o", "fsec_replacement.a" },
        .count = 3,
        .objects = 3,
        .undefined = true,
        .oracle_failures = 3,
    },
    {
        .name = "global exclusion keeps live weak reference strong",
        .inputs = { "fsec_start.o", "fsec_provider.o", "fsec_discarded_ref.o" },
        .count = 3,
        .objects = 4,
        .undefined = true,
        .oracle_failures = 3,
    },
    {
        .name = "weak reference finds direct replacement",
        .inputs = { "fsec_start.o", "fsec_provider.o", "fsec_discarded_ref.o", "fsec_replacement.o" },
        .count = 4,
        .objects = 5,
        .replacement = true,
        .oracle_failures = 2,
    },
    {
        .name = "weak reference does not extract replacement",
        .inputs = { "fsec_start.o", "fsec_provider.o", "fsec_discarded_ref.o", "fsec_replacement.a" },
        .count = 4,
        .objects = 4,
        .undefined = true,
        .oracle_failures = 3,
    },
    {
        .name = "direct link order",
        .inputs = { "fsec_start.o", "fsec_order.o" },
        .count = 2,
        .objects = 3,
        .link_order = true,
    },
    {
        .name = "selected link order member",
        .inputs = { "fsec_start.o", "fsec_order.a" },
        .count = 2,
        .objects = 3,
        .link_order = true,
    },
    {
        .name = "unselected link order member",
        .inputs = { "fsec_start.o", "fsec_provider.o", "fsec_order.a" },
        .count = 3,
        .objects = 3,
    },
    {
        .name = "excluded link order",
        .inputs = { "fsec_start.o", "fsec_excluded_order.o" },
        .count = 2,
        .objects = 3,
    },
    {
        .name = "nonallocated exclusion",
        .inputs = { "fsec_start.o", "fsec_nonalloc.o", "fsec_replacement.a" },
        .count = 3,
        .objects = 3,
    },
    {
        .name = "nonallocated note exclusion",
        .inputs = { "fsec_start.o", "fsec_note.o" },
        .count = 2,
        .objects = 3,
    },
    {
        .name = "weak metadata survives exclusion",
        .inputs = { "fsec_start.o", "fsec_weak.o", "fsec_weak_ref.o" },
        .count = 3,
        .objects = 4,
        .weak = true,
    },
};

static bool foreign_section_flags_test_compile(ForeignTestTally* tally, const char* directory, Arena* arena)
{
    ForeignTestPath source;
    ForeignTestPath object;
    ForeignTestPath output;
    ForeignTestPath errors;
    snprintf(output, sizeof(output), "%s/fsec_compile.out", directory);
    snprintf(errors, sizeof(errors), "%s/fsec_compile.err", directory);
    bool result = true;
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(foreign_section_flags_test_sources); i += 1)
    {
        const char* fixture = foreign_section_flags_test_sources[i];
        char relative[64];
        snprintf(relative, sizeof(relative), "%s.s", fixture);
        const bool available = test_fixture_path(source, sizeof(source), "tests/foreign/section-flags", relative) && access(source, R_OK) == 0;
        snprintf(object, sizeof(object), "%s/%s.o", directory, fixture);
        char* arguments[] = { (char*)"cc", (char*)"-c", source, (char*)"-o", object, 0 };
        const bool compiled = available && object_test_run(arguments, output, errors) == 0;
        foreign_test_expect(tally, compiled, "assemble section flags fixture", fixture);
        result = compiled && result;
    }
    static const char* const names[] = { "fsec_provider", "fsec_provider_thin", "fsec_replacement", "fsec_order" };
    static const char* const members[] = { "fsec_provider.o", "fsec_provider.o", "fsec_replacement.o", "fsec_order.o" };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(names); i += 1)
    {
        char archive[64];
        snprintf(archive, sizeof(archive), "%s.a", names[i]);
        const bool made = foreign_test_archive(directory, archive, &members[i], 1, i == 1, arena) != 0;
        foreign_test_expect(tally, made, "archive section flags fixture", names[i]);
        result = made && result;
    }
    return result;
}

// GNU ld accepts a later direct replacement for a referenced excluded definition; lld instead diagnoses the original
// discarded section. Both refuse a replacement archive after the excluded definition, which blocks its extraction.
static void foreign_section_flags_test_oracles(ForeignTestTally* tally, const char* directory, char** inputs, const ForeignSectionFlagsTestCase* fixture, Arena* arena)
{
    static const char* const linkers[] = { "ld.bfd", "ld.lld" };
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(linkers); i += 1)
    {
        const uint64_t saved = arena->length;
        ForeignTestPath executable;
        ForeignTestPath output;
        ForeignTestPath errors;
        snprintf(executable, sizeof(executable), "%s/fsec_oracle_%u", directory, i);
        snprintf(output, sizeof(output), "%s/fsec_oracle.out", directory);
        snprintf(errors, sizeof(errors), "%s/fsec_oracle.err", directory);
        char* arguments[16] = { (char*)linkers[i], (char*)"-static", (char*)"-e", (char*)"_start", (char*)"-o", executable };
        for (uint32_t j = 0; j < fixture->count; j += 1)
        {
            arguments[6 + j] = inputs[j];
        }
        const int status = object_test_run(arguments, output, errors);
        const bool fails = (fixture->oracle_failures >> i & 1) != 0;
        const String8 diagnostic = fails ? foreign_test_read(arena, errors) : (String8){ 0 };
        const char* expected = i == 0 ? "undefined reference" : "discarded section";
        const bool rejected = status != 0 && diagnostic.length != 0 && memmem(diagnostic.pointer, diagnostic.length, expected, strlen(expected)) != 0;
        char detail[192];
        snprintf(detail, sizeof(detail), "%s, %s", fixture->name, linkers[i]);
        foreign_test_expect(tally, fails ? rejected : status == 0, "external section flags link result", detail);
        if (!fails && status == 0)
        {
            char* run[] = { executable, 0 };
            foreign_test_expect(tally, object_test_run(run, output, errors) == 42, "external retained code executes", detail);
        }
        arena_pop_to(arena, saved);
    }
}

static void foreign_section_flags_test_case(ForeignTestTally* tally, const char* directory, const ForeignSectionFlagsTestCase* fixture, Arena* arena, bool cross_check)
{
    const uint64_t saved = arena->length;
    char* inputs[4] = { 0 };
    bool ready = true;
    for (uint32_t i = 0; i < fixture->count; i += 1)
    {
        inputs[i] = foreign_test_path(directory, fixture->inputs[i], arena);
        ready = ready && inputs[i] != 0;
    }
    ForeignCommand command = { 0 };
    ready = ready && foreign_test_command(&command, inputs, fixture->count, arena);
    command.partition_records = BUSTER_FOREIGN_TEST_PARTITION_RECORDS;
    foreign_test_expect(tally, ready, "prepare section flags command", fixture->name);
    for (uint32_t path = 0; ready && path < 2; path += 1)
    {
        for (uint32_t l = 0; l < BUSTER_ARRAY_LENGTH(foreign_test_lanes); l += 1)
        {
            Foreign foreign;
            foreign_run(&foreign, &command, path == 0 ? FOREIGN_PATH_EXACT : FOREIGN_PATH_VECTOR, foreign_test_lanes[l], 0);
            const bool resolved = foreign.failure.error == FOREIGN_ERROR_NONE && foreign.object_count == fixture->objects;
            foreign_test_expect(tally, resolved, "resolve excluded definitions without inventing references", fixture->name);
            for (uint32_t mode = 0; resolved && mode < 3; mode += 1)
            {
                const uint64_t iteration = arena->length;
                Arena names = arena_reserve(1ull << 24);
                ForeignLink converted = { 0 };
                const ForeignLinkOptions options = { .entry = foreign_string("_start") };
                const ForeignLinkResult built = mode == 2 ? foreign_link_build_for_gc(&converted, &foreign, arena, &names, RUNTIME_KIND_STATIC, (String8){ 0 }, options) :
                                                          foreign_link_build_kind(&converted, &foreign, arena, &names, mode == 0 ? RUNTIME_KIND_STATIC : RUNTIME_KIND_SHARED,
                                                                                  (String8){ 0 }, options);
                const ForeignLinkError expected = fixture->link_order ? FOREIGN_LINK_ERROR_IMPORT : fixture->undefined && mode == 0 ? FOREIGN_LINK_ERROR_UNDEFINED : FOREIGN_LINK_ERROR_NONE;
                char detail[192];
                snprintf(detail, sizeof(detail), "%s, path %u, lanes %u, mode %u: error %u, import %u, section %u", fixture->name, path, foreign_test_lanes[l], mode,
                         (unsigned)built.error, (unsigned)built.import.error, built.import.section);
                foreign_test_expect(tally, built.error == expected, "section flags conversion result", detail);
                if (fixture->link_order && built.error == expected)
                {
                    const ForeignObject* object = built.object < foreign.object_count ? &foreign.objects[built.object] : 0;
                    const bool identified = object != 0 && built.import.section != 0 && built.import.section < object->elf.section_count;
                    const Elf64_Shdr header = identified ? import_section_header(&object->elf, built.import.section) : (Elf64_Shdr){ 0 };
                    foreign_test_expect(tally, identified && built.import.error == IMPORT_ERROR_UNSUPPORTED && (header.sh_flags & SHF_LINK_ORDER) != 0 &&
                                        built.import.offset == object->elf.section_offset + (uint64_t)built.import.section * sizeof(Elf64_Shdr),
                                        "link order refusal identifies its original section", detail);
                }
                else if (built.error == FOREIGN_LINK_ERROR_NONE && !fixture->undefined)
                {
                    foreign_test_expect(tally, link_check(&converted.link) == LINK_ERROR_NONE && foreign_link_test_symbol(&foreign, &converted, "fsec_data") == 0 &&
                                        foreign_link_test_symbol(&foreign, &converted, "fsec_missing") == 0 &&
                                        (foreign_link_test_symbol(&foreign, &converted, "fsec_discarded") != 0) == fixture->replacement,
                                        "excluded definitions and references have no output symbols", detail);
                    const SymbolId hidden_bound = foreign_link_test_symbol(&foreign, &converted, "__start_fsec_hidden");
                    foreign_test_expect(tally, hidden_bound == 0 || (converted.link.symbols.atom[hidden_bound] == 0 && converted.link.symbols.source[hidden_bound] == BUSTER_LINK_SOURCE_NONE),
                                        "excluded sections do not define start bounds", detail);
                    if (fixture->weak)
                    {
                        const SymbolId weak = foreign_link_test_symbol(&foreign, &converted, "fsec_weak");
                        const SymbolId hidden = foreign_link_test_symbol(&foreign, &converted, "fsec_hidden_weak");
                        foreign_test_expect(tally, weak != 0 && hidden != 0 && converted.link.symbols.atom[weak] == 0 && converted.link.symbols.atom[hidden] == 0 &&
                                            (converted.link.symbols.flags[weak] & (BUSTER_LINK_SYMBOL_TYPE | BUSTER_LINK_SYMBOL_BINDING)) == (BUSTER_LINK_SYMBOL_OBJECT | BUSTER_LINK_SYMBOL_WEAK) &&
                                            (converted.link.symbols.flags[hidden] & (BUSTER_LINK_SYMBOL_TYPE | BUSTER_LINK_SYMBOL_BINDING | BUSTER_LINK_SYMBOL_VISIBILITY)) ==
                                            (BUSTER_LINK_SYMBOL_OBJECT | BUSTER_LINK_SYMBOL_WEAK | BUSTER_LINK_SYMBOL_HIDDEN),
                                            "excluded weak definitions retain reference type and visibility", detail);
                    }
                    for (uint32_t id = 1; id < foreign.object_count; id += 1)
                    {
                        const ForeignObject* object = &foreign.objects[id];
                        for (uint32_t section = 1; section < object->elf.section_count; section += 1)
                        {
                            const Elf64_Shdr header = import_section_header(&object->elf, section);
                            foreign_test_expect(tally, (header.sh_flags & SHF_EXCLUDE) == 0 || converted.objects[id].section_atoms[section] == 0,
                                                "excluded bytes have no output atom", detail);
                        }
                    }
                    if (mode == 0)
                    {
                        ForeignTestPath executable;
                        ForeignTestPath output;
                        ForeignTestPath errors;
                        snprintf(executable, sizeof(executable), "%s/fsec_run_%u_%u", directory, path, foreign_test_lanes[l]);
                        snprintf(output, sizeof(output), "%s/fsec_run.out", directory);
                        snprintf(errors, sizeof(errors), "%s/fsec_run.err", directory);
                        const SymbolId entry = foreign_link_test_symbol(&foreign, &converted, "_start");
                        ExecutableResult written = { 0 };
                        const bool emitted = executable_test_write(&converted.link, entry, foreign_string(executable), foreign_test_lanes[l], &written, 0, 0);
                        char* run[] = { executable, 0 };
                        foreign_test_expect(tally, emitted && object_test_run(run, output, errors) == 42, "execute retained code and replacement definitions", detail);
                    }
                }
                arena_release(&names);
                arena_pop_to(arena, iteration);
            }
            foreign_release(&foreign);
        }
    }
    if (ready && cross_check)
    {
        foreign_section_flags_test_oracles(tally, directory, inputs, fixture, arena);
    }
    arena_pop_to(arena, saved);
}

static bool foreign_section_flags_test(const char* directory, Arena* arena, bool cross_check)
{
    ForeignTestTally tally = { .check = "foreign section flags" };
    const uint64_t saved = arena->length;
    if (foreign_section_flags_test_compile(&tally, directory, arena))
    {
        for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(foreign_section_flags_test_cases); i += 1)
        {
            foreign_section_flags_test_case(&tally, directory, &foreign_section_flags_test_cases[i], arena, cross_check);
        }
    }
    arena_pop_to(arena, saved);
    return foreign_test_report(&tally);
}
