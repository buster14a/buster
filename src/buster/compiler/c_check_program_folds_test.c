// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #221's selector integration tests: what Tier 0, the selector the C driver runs, does with loads where it folds them
// into their consumers and where it mustn't, read from its records with the resolved effects (x86_instructions_effects).
// Tier 0 folds a local's home (a register or a frame slot) into the entry that uses it, and x = x op v into one
// read-modify-write; it folds no load through a pointer. So, by both paths' lowerings and Tier 0's twins:
//   - a volatile object is read as often as the source reads it: twice for g + g, once for a value used twice;
//   - a volatile increment reads it once and writes it once (one record or two);
//   - a load through a pointer stays on its side of a store through the same pointer;
//   - an atomic increment writes its object only with a locked form, its own lock xadd (#1059: no helper's call);
// and natively against clang, locals whose homes are folded, read and written through pointers to them between their
// uses. Include after c_check_program_copy_test.c.

// A function's accesses to memory other than its frame's (rsp's, and rbp's with a frame pointer), in its records'
// order: 'r' a read, 'w' a write, 'm' both in one record; and whether it calls.
typedef struct CheckTestFolds CheckTestFolds;
struct CheckTestFolds
{
    char accesses[16];
    uint32_t unlocked_writes;
    bool call;
};

static CheckTestFolds check_test_folds_summary(const Tier0Code* code, Arena* arena)
{
    CheckTestFolds folds = { 0 };
    uint64_t* reads = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, (uint64_t)code->count + 1);
    uint64_t* writes = BUSTER_ARENA_PUSH_ARRAY(arena, uint64_t, (uint64_t)code->count + 1);
    uint32_t count = 0;
    if (reads != 0 && writes != 0)
    {
        x86_instructions_effects(code->records, code->count, reads, writes);
        for (uint32_t r = 0; r < code->count; r += 1)
        {
            const X86Instruction* record = &code->records[r];
            const X86Effects* effects = x86_effects(record->form);
            const uint32_t base = record->rm & 15;
            const bool frame = (record->mode & BUSTER_X86_MODE_BASE) != 0 && (base == X86_REGISTER_RSP || (base == X86_REGISTER_RBP && code->frame_pointer));
            const bool operand = (record->mode & BUSTER_X86_MODE_MEMORY) != 0 && !frame && (effects->memory & BUSTER_X86_MEMORY_EFFECT_ADDRESS) == 0;
            const bool read = (reads[r] & BUSTER_X86_RESOURCE_MEMORY) != 0;
            const bool written = (writes[r] & BUSTER_X86_RESOURCE_MEMORY) != 0;
            if (operand && (read || written) && count + 1 < sizeof(folds.accesses))
            {
                folds.accesses[count] = read && written ? 'm' : read ? 'r' : 'w';
                count += 1;
            }
            folds.unlocked_writes += operand && written && (effects->memory & BUSTER_X86_MEMORY_EFFECT_ATOMIC) == 0;
            folds.call |= x86_effects_control(effects) == BUSTER_X86_CONTROL_CALL;
        }
    }
    return folds;
}

// #4281: object-access widths and counts checked against clang 23.1.4 -O0 on tests/checker/volatile-reads.c.
// Count memory reads and their bytes in the emitted records, including frame accesses: a LOCAL narrowed by its
// consumer used to read one byte instead of four, and a discarded LOCAL or record read none. The large record has
// one loop load and its two tail loads;
// its loop bound covers 4096 bytes, while the entry limit makes an object-size-dependent unrolling fail this test.
static void check_test_program_volatile_reads(CheckTest* test)
{
    typedef struct CheckTestVolatileRead CheckTestVolatileRead;
    struct CheckTestVolatileRead
    {
        const char* name;
        uint32_t reads;
        uint32_t bytes;
        uint32_t marked;
        bool loop;
    };
    static const CheckTestVolatileRead cases[] = {
        { "narrow_local", 1, 4, 1, false },
        { "discard_local", 1, 4, 1, false },
        { "discard_parameter", 1, 4, 1, false },
        { "twice_local", 2, 8, 2, false },
        { "discard_record", 1, 8, 1, false },
        { "discard_comma", 2, 16, 2, false },
        { "discard_conditional", 2, 16, 2, false },
        { "discard_mixed_conditional", 1, 8, 1, false },
        { "discard_plain", 0, 0, 0, false },
        { "discard_unqualified", 0, 0, 0, false },
        { "discard_odd", 3, 13, 3, false },
        { "discard_large", 3, 11, 3, true },
        { "assign_record", 1, 8, 0, false },
        { "discard_address", 0, 0, 0, false },
        { "discard_size", 0, 0, 0, false },
        { "discard_statement", 1, 8, 1, false },
        { "discard_selected", 1, 8, 1, false },
        { "discard_compound", 2, 12, 2, false },
        { "discard_conditional_assignment", 2, 16, 1, false },
        { "discard_cast", 1, 8, 1, false },
        { "discard_qualified_cast", 1, 8, 1, false },
        { "discard_union_cast", 1, 4, 1, false },
    };
    CheckTestFixtures fixture = { .storage = arena_reserve(UINT64_C(1) << 20) };
    char path[PATH_MAX + 128];
    snprintf(path, sizeof(path), "%s/checker/volatile-reads.c", check_test_fixture_root);
    uint64_t length = 0;
    const char* source = fixture.storage.base != NULL ? check_test_fixture_read(&fixture, path, &length) : NULL;
    static InternTable identifiers;
    static Preprocessor pp;
    static Parser parser;
    const PPOptions preprocessing = { .language = { .standard = 2017, .gnu = true }, .no_standard_includes = true };
    CheckTestTypes types = { 0 };
    Arena input_arena = arena_reserve(UINT64_C(1) << 26);
    Arena output = arena_reserve(UINT64_C(1) << 26);
    Arena bytes = arena_reserve(UINT64_C(1) << 22);
    Arena scratch = arena_reserve(UINT64_C(1) << 26);
    const ParseOptions parsing = { 0 };
    const CheckOptions checking = { 0 };
    CheckInput input = { 0 };
    CheckStream stream = { 0 };
    CheckInitializers plans = { 0 };
    CheckAsms asms = { 0 };
    CheckProgram program = { 0 };
    CheckProgramCode code = { 0 };
    bool ready = source != NULL && length != 0 && length <= UINT32_MAX && input_arena.base != NULL && output.base != NULL &&
                 bytes.base != NULL && scratch.base != NULL && intern_initialize(&identifiers) && pp_initialize(&pp, &preprocessing, &identifiers) &&
                 pp_run_source(&pp, path, (const uint8_t*)source, (uint32_t)length) && check_test_types_open(&types) &&
                 parse_initialize(&parser, &parsing, preprocessing.language) && parse_translation_unit(&parser, &pp) && parser.errors == 0 &&
                 check_input(&input, &parser, &pp, &types.table, &input_arena, &scratch) &&
                 check_graph_run(&types.table, &input.graph, &input_arena, &scratch, &checking, &stream) && stream.report_count == 0 &&
                 check_initializers_run(&plans, &input, &stream, &parser, &types.table, &input_arena, &scratch) &&
                 check_asms_run(&asms, &input, &stream, &types.table, &input_arena, &scratch);
    const CheckProgramOptions options = { .initializers = &plans, .asms = &asms, .identifiers = &identifiers };
    ready = ready && check_program(&program, &parser, &input, &stream, &types.table, options, &input_arena, &scratch) &&
            check_program_emit(&code, &program, &parser, &identifiers, (LinkCapacity){ 0 }, false, &output, &bytes, &scratch, NULL, NULL, false, true);
    check_test_expect(test, ready && code.lowered.count == BUSTER_ARRAY_LENGTH(cases), "volatile reads: all functions lower");
    for (uint32_t f = 0; ready && f < code.lowered.count && f < BUSTER_ARRAY_LENGTH(cases); f += 1)
    {
        const Tier0Function* function = code.lowered.functions + f;
        uint32_t marked = 0;
        uint32_t backward = 0;
        bool loop_bound = false;
        for (uint32_t i = 0; i < function->count; i += 1)
        {
            marked += function->kinds[i] == BUSTER_TYPED_LOAD && (function->values[i] & BUSTER_TYPED_ACCESS_VOLATILE) != 0;
            backward += function->kinds[i] == BUSTER_TYPED_JUMP && function->values[i] < i;
            loop_bound = loop_bound || (function->kinds[i] == BUSTER_TYPED_CONST && function->values[i] == 512);
        }
        const Tier0Code compiled = tier0_compile(function, &scratch);
        const bool valid = compiled.error == TIER0_OK && x86_validate(compiled.records, compiled.count) == compiled.count;
        uint64_t* reads = BUSTER_ARENA_PUSH_ARRAY(&scratch, uint64_t, (uint64_t)compiled.count + 1);
        uint64_t* writes = BUSTER_ARENA_PUSH_ARRAY(&scratch, uint64_t, (uint64_t)compiled.count + 1);
        uint32_t read_count = 0;
        uint32_t read_bytes = 0;
        if (valid && reads != NULL && writes != NULL)
        {
            x86_instructions_effects(compiled.records, compiled.count, reads, writes);
            for (uint32_t r = 0; r < compiled.count; r += 1)
            {
                const X86Instruction* record = compiled.records + r;
                const X86Effects* effects = x86_effects(record->form);
                const bool memory = (record->mode & BUSTER_X86_MODE_MEMORY) != 0 && (effects->memory & BUSTER_X86_MEMORY_EFFECT_ADDRESS) == 0;
                if (memory && (reads[r] & BUSTER_X86_RESOURCE_MEMORY) != 0)
                {
                    read_count += 1;
                    read_bytes += x86_form_description(record->form)->operand_bytes;
                }
            }
        }
        char description[256];
        snprintf(description, sizeof(description), "volatile reads: %s has %u marked loads, %u native reads of %u bytes (got %u, %u, %u)",
                 cases[f].name, cases[f].marked, cases[f].reads, cases[f].bytes, marked, read_count, read_bytes);
        check_test_expect(test, valid && reads != NULL && writes != NULL && marked == cases[f].marked && read_count == cases[f].reads &&
                                    read_bytes == cases[f].bytes && backward == (cases[f].loop ? 1u : 0u) &&
                                    (!cases[f].loop || (loop_bound && function->count <= 96)), description);
    }
    parse_release(&parser);
    check_test_types_close(&types);
    arena_release(&scratch);
    arena_release(&bytes);
    arena_release(&output);
    arena_release(&input_arena);
    pp_release(&pp);
    intern_release(&identifiers);
    arena_release(&fixture.storage);
}

static void check_test_program_folds(CheckTest* test, const char* clang)
{
    // The functions in source order, the lowering's order of a unit's definitions, and what each must do.
    static const char source[] = "volatile int g;"
                                 "int a;"
                                 "int twice(void){return g+g;}"
                                 "int once(void){int v=g;return v+v;}"
                                 "void bump(void){g+=1;}"
                                 "int alias(int*p){int x=*p;*p=7;return x+*p;}"
                                 "int fetch(void){return __atomic_fetch_add(&a,1,__ATOMIC_SEQ_CST);}";
    static InternTable identifiers;
    static Preprocessor pp;
    static Parser parser;
    const PPOptions preprocessing = { .language = { .standard = 2017, .gnu = true }, .no_standard_includes = true };
    const bool preprocessed = intern_initialize(&identifiers) && pp_initialize(&pp, &preprocessing, &identifiers) &&
                              pp_run_source(&pp, "folds", (const uint8_t*)source, (uint32_t)strlen(source));
    check_test_expect(test, preprocessed, "folds: the source preprocesses");
    for (uint32_t path = 0; preprocessed && path < 2; path += 1)
    {
        CheckTestTypes types = { 0 };
        Arena input_arena = arena_reserve(UINT64_C(1) << 26);
        Arena output = arena_reserve(UINT64_C(1) << 26);
        Arena bytes = arena_reserve(UINT64_C(1) << 22);
        Arena scratch = arena_reserve(UINT64_C(1) << 26);
        const ParseOptions parsing = { .scalar = path == 0 };
        const CheckOptions checking = { 0 };
        CheckInput input = { 0 };
        CheckStream stream = { 0 };
        CheckInitializers plans = { 0 };
        CheckAsms asms = { 0 };
        CheckProgram program = { 0 };
        CheckProgramCode code = { 0 };
        bool ready = input_arena.base != 0 && output.base != 0 && bytes.base != 0 && scratch.base != 0 && check_test_types_open(&types) &&
                     parse_initialize(&parser, &parsing, preprocessing.language) && parse_translation_unit(&parser, &pp) && parser.errors == 0 &&
                     check_input(&input, &parser, &pp, &types.table, &input_arena, &scratch) &&
                     check_graph_run(&types.table, &input.graph, &input_arena, &scratch, &checking, &stream) && stream.report_count == 0 &&
                     check_initializers_run(&plans, &input, &stream, &parser, &types.table, &input_arena, &scratch) &&
                     check_asms_run(&asms, &input, &stream, &types.table, &input_arena, &scratch);
        const CheckProgramOptions options = { .initializers = &plans, .asms = &asms, .identifiers = &identifiers, .scalar = path == 0 };
        ready = ready && check_program(&program, &parser, &input, &stream, &types.table, options, &input_arena, &scratch) &&
                check_program_emit(&code, &program, &parser, &identifiers, (LinkCapacity){ 0 }, path == 0, &output, &bytes, &scratch, NULL, NULL, false, true);
        char description[160];
        snprintf(description, sizeof(description), "folds: the functions lower by the %s path", path == 0 ? "scalar" : "vector");
        check_test_expect(test, ready && code.lowered.count == 5, description);
        static const char* const names[5] = { "g + g", "a value of g used twice", "g += 1", "a load, a store and a load through p", "an atomic increment" };
        for (uint32_t f = 0; ready && f < 5; f += 1)
        {
            const Tier0Code vector = tier0_compile(&code.lowered.functions[f], &scratch);
            const bool compiled = vector.error == TIER0_OK && x86_validate(vector.records, vector.count) == vector.count;
            const CheckTestFolds folds = compiled ? check_test_folds_summary(&vector, &scratch) : (CheckTestFolds){ { 0 }, 0, false };
            bool expected = false;
            switch (f)
            {
            case 0:
                expected = strcmp(folds.accesses, "rr") == 0;
                break;
            case 1:
                expected = strcmp(folds.accesses, "r") == 0;
                break;
            case 2:
                expected = strcmp(folds.accesses, "rw") == 0 || strcmp(folds.accesses, "m") == 0;
                break;
            case 3:
                expected = strcmp(folds.accesses, "rwr") == 0;
                break;
            default:
                // The builtin is the typed stream's ATOMIC_RMW (#1059), its lock xadd the one access, which reads and
                // writes its object; no call, and no unlocked write.
                expected = !folds.call && folds.unlocked_writes == 0 && strcmp(folds.accesses, "m") == 0;
                break;
            }
            snprintf(description, sizeof(description), "folds (%s path): %s accesses memory as \"%s\"%s", path == 0 ? "scalar" : "vector", names[f], folds.accesses,
                     folds.unlocked_writes != 0 ? ", with an unlocked write" : "");
            check_test_expect(test, compiled && expected, description);
        }
        parse_release(&parser);
        check_test_types_close(&types);
        arena_release(&scratch);
        arena_release(&bytes);
        arena_release(&output);
        arena_release(&input_arena);
    }
    pp_release(&pp);
    intern_release(&identifiers);
    // Folded homes against writes through pointers to them, natively against clang: x's home read into x + 1 before *q
    // stores 7 into it, x = x op v with x written through q between, and a value read before a call that changes it.
    check_test_program_suite(test, "checker/programs/program-folds", clang);
    check_test_program_volatile_reads(test);
}
