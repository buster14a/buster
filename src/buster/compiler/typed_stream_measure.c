// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4400 (#4336's step 0): the shape of the typed streams a back end reads, counted.
//
//   build/compiler measure-typed-streams [--functions] [preprocessor options] file...
//
// Each file is checked, its program prepared and its definitions selected and lowered as -c lowers them
// (lower_source_open, check_program_lower), and every function's stream (Tier0Function) is read once. The report is
// what #4336's sweeps are designed from, summed over the files:
//
//   - entries by kind and class, functions by size, locals and how many definitions each promotable one has;
//   - blocks (a run of entries between leaders: an entry after a transfer, a transfer's target, a label), their edges,
//     the blocks with several predecessors, and how many values the stack holds where a block starts;
//   - loops by their layout interval (a header is an entry some transfer at or after it goes to; its interval ends at
//     the last such transfer), the loops a transfer from outside the interval enters past the header ("irregular"),
//     the intervals that cross without nesting, and the promotable locals stored in each interval;
//   - what a conditional branch tests, what a PTR_ADD's operands are and who reads its result, and what the address of
//     a load or a store is made of, by a model of the stack that forgets every value at a block's start;
//   - calls by target (indirect, a function the same file defines, another), and what reading each defined callee's
//     stream once at every direct call of it would read, by the callee's size;
//   - the functions #4340's first slice takes: of scalar kinds and classes alone, with and without jump tables, and the
//     functions each refused family has.
//
// An indirect jump's edges are its table's labels', or every address-taken label's for a goto *. --functions adds a
// line a function, in the file's order, whose name --tier1-function-work's lines have too.
//
// This is a measurement outside the compile path: one ordered pass a function, with no vector path of its own.
#ifndef BUSTER_TYPED_STREAM_MEASURE_INCLUDED
#define BUSTER_TYPED_STREAM_MEASURE_INCLUDED

// A source file prepared as -c prepares it, up to its selected program (check_program_select_mode's
// C_LOWERING_REACHABLE): the stages that succeeded, and what each made. lower_source_close releases it.
typedef struct LowerSource LowerSource;
struct LowerSource
{
    InternTable identifiers;
    Preprocessor pp;
    Parser parser;
    Arena option_arena;
    CheckCorpusPath path;
    CheckDataPrepared data;
    CheckProgram program;
    CheckProgramSelection selected;
    bool valid;
    bool preprocessed;
    bool accepted;
    bool exhausted;
    bool prepared;
};

static bool lower_source_open(LowerSource* source, const char* file, char** options, uint32_t option_count)
{
    source->option_arena = arena_reserve(UINT64_C(1) << 24);
    char** own = BUSTER_ARENA_PUSH_ARRAY(&source->option_arena, char*, (uint64_t)option_count + 2);
    bool valid = own != 0;
    for (uint32_t i = 0; valid && i < option_count; i += 1)
    {
        own[i] = options[i];
    }
    PPOptions pp_options;
    const char* input = 0;
    const char* output_file = 0;
    bool markers = false;
    if (valid)
    {
        own[option_count] = (char*)file;
    }
    valid = valid && pp_parse_options((int)option_count + 1, own, &pp_options, &source->option_arena, &input, &output_file, &markers) && output_file == 0 && input != 0;
    pp_options.semantic_pragmas = true;
    source->path = (CheckCorpusPath){ 0 };
    source->data = (CheckDataPrepared){ 0 };
    source->program = (CheckProgram){ 0 };
    source->selected = (CheckProgramSelection){ 0 };
    source->valid = valid;
    source->preprocessed = valid && intern_initialize(&source->identifiers) && pp_initialize(&source->pp, &pp_options, &source->identifiers) && pp_run(&source->pp, input);
    source->accepted = source->preprocessed && check_corpus_check_policy(&source->path, &source->parser, &source->pp, false, pp_options.quiet);
    source->exhausted = source->preprocessed && !source->accepted && source->path.resource;
    CheckCorpusPath* path = &source->path;
    bool prepared = source->accepted && check_data_prepare(&source->data, &path->input, &path->stream, &path->initializers, &path->types,
                                                           &path->output_arena, &path->scratch);
    const CheckProgramOptions program_options = {
        .initializers = &path->initializers,
        .asms = &path->asms,
        .identifiers = source->pp.table,
        .initializer_references = source->data.references,
        .initializer_reference_count = source->data.reference_count,
        .target = source->pp.options.target,
        .predefines = &source->pp.options.predefines,
    };
    prepared = prepared && check_program(&source->program, &source->parser, &path->input, &path->stream, &path->types, program_options, &path->output_arena, &path->scratch);
    prepared = prepared && check_program_select_mode(&source->selected, &source->program, &source->data, C_LOWERING_REACHABLE, false, &path->output_arena, &path->scratch);
    source->prepared = prepared && (tier0_initialized || (x86_encoder_initialize() && x86_semantics_initialize() && tier0_initialize()));
    return valid;
}

static void lower_source_close(LowerSource* source)
{
    check_corpus_close(&source->path);
    parse_release(&source->parser);
    pp_release(&source->pp);
    intern_release(&source->identifiers);
    arena_release(&source->option_arena);
}

static const char* lower_source_failure(const LowerSource* source)
{
    return !source->preprocessed ? "it couldn't be preprocessed" : source->exhausted ? "the checker ran out of a resource" :
           !source->accepted ? "the checker rejected it" : "its program couldn't be prepared";
}

typedef enum StreamCensusShape
{
    // A value this block did not make: every value on the stack where a block starts.
    STREAM_CENSUS_UNKNOWN,
    STREAM_CENSUS_CONSTANT,
    STREAM_CENSUS_VALUE,
    STREAM_CENSUS_ADDRESS,
    STREAM_CENSUS_POINTER,
    // A comparison's truth value, and one of a value against a constant zero.
    STREAM_CENSUS_COMPARISON,
    STREAM_CENSUS_TEST
} StreamCensusShape;

typedef enum StreamCensusRoot
{
    STREAM_CENSUS_ROOT_LOCAL,
    STREAM_CENSUS_ROOT_LOADED,
    STREAM_CENSUS_ROOT_OBJECT,
    STREAM_CENSUS_ROOT_SYMBOL,
    STREAM_CENSUS_ROOT_COMPUTED,
    STREAM_CENSUS_ROOT_BLOCK,
    STREAM_CENSUS_ROOT_CALL,
    STREAM_CENSUS_ROOT_SCALAR,
    STREAM_CENSUS_ROOT_GLOBAL,
    STREAM_CENSUS_ROOTS
} StreamCensusRoot;

static const char* const stream_census_root_names[STREAM_CENSUS_ROOTS] = {
    "a pointer in a local",
    "a loaded pointer",
    "a frame object",
    "a symbol",
    "a computed value",
    "a value from another block",
    "a call's result",
    "an address-taken scalar local",
    "a loaded global",
};

typedef enum StreamCensusReader
{
    STREAM_CENSUS_READER_ACCESS,
    STREAM_CENSUS_READER_POINTER,
    STREAM_CENSUS_READER_STORED,
    STREAM_CENSUS_READER_ARGUMENT,
    STREAM_CENSUS_READER_VALUE,
    STREAM_CENSUS_READER_COMPARISON,
    STREAM_CENSUS_READER_RETURN,
    STREAM_CENSUS_READER_ARITHMETIC,
    STREAM_CENSUS_READER_CONVERSION,
    STREAM_CENSUS_READERS
} StreamCensusReader;

static const char* const stream_census_reader_names[STREAM_CENSUS_READERS] = {
    "a load or a store, as its address",
    "another PTR_ADD",
    "a local or a global, stored",
    "a call, as an argument",
    "a store, as its value",
    "a comparison",
    "a return",
    "arithmetic",
    "a conversion",
};

typedef enum StreamCensusTest
{
    STREAM_CENSUS_TEST_ZERO_COMPARISON,
    STREAM_CENSUS_TEST_ZERO_VALUE,
    STREAM_CENSUS_TEST_COMPARISON,
    STREAM_CENSUS_TEST_OTHER,
    STREAM_CENSUS_TESTS
} StreamCensusTest;

static const char* const stream_census_test_names[STREAM_CENSUS_TESTS] = {
    "a comparison with zero of a comparison",
    "a comparison with zero of a value",
    "a comparison",
    "another value",
};

// What #4340's first slice refuses, a function counted under each it has.
typedef enum StreamCensusFamily
{
    STREAM_CENSUS_FAMILY_AGGREGATES,
    STREAM_CENSUS_FAMILY_INT128,
    STREAM_CENSUS_FAMILY_X87,
    STREAM_CENSUS_FAMILY_VECTORS,
    STREAM_CENSUS_FAMILY_MASKS,
    STREAM_CENSUS_FAMILY_ROWS,
    STREAM_CENSUS_FAMILY_VARIADIC,
    STREAM_CENSUS_FAMILY_DYNAMIC_STACK,
    STREAM_CENSUS_FAMILY_ATOMICS,
    STREAM_CENSUS_FAMILY_VOLATILES,
    STREAM_CENSUS_FAMILY_SEGMENTS,
    STREAM_CENSUS_FAMILY_ASM,
    STREAM_CENSUS_FAMILY_LABELS,
    STREAM_CENSUS_FAMILY_TABLES,
    STREAM_CENSUS_FAMILY_TAIL_CALLS,
    STREAM_CENSUS_FAMILY_RETURNS_TWICE,
    STREAM_CENSUS_FAMILY_GUARDED,
    STREAM_CENSUS_FAMILIES
} StreamCensusFamily;

static const char* const stream_census_family_names[STREAM_CENSUS_FAMILIES] = {
    "aggregates",
    "int128",
    "x87",
    "vectors",
    "masks",
    "x86-rows",
    "variadic-definition",
    "dynamic-stack",
    "atomics",
    "volatiles",
    "segments",
    "asm",
    "address-taken-labels",
    "jump-tables",
    "tail-calls",
    "returns-twice",
    "stack-protector",
};

// The families Tier 1 leaves to Tier 0 today, which the slice doesn't count as its own to take.
#define BUSTER_STREAM_CENSUS_TIER0 ((1u << STREAM_CENSUS_FAMILY_RETURNS_TWICE) | (1u << STREAM_CENSUS_FAMILY_GUARDED))

static const char* const stream_census_kind_names[BUSTER_TYPED_KINDS] = {
    "NONE", "CONST", "LOCAL", "LOCAL_ADDRESS", "GLOBAL", "GLOBAL_ADDRESS", "DUP", "NEG", "NOT", "CONVERT", "LOAD", "ADD", "SUB", "MUL",
    "DIV", "MOD", "AND", "OR", "XOR", "SHL", "SHR", "PTR_ADD", "EQ", "NE", "LT", "LE", "GT", "GE", "STORE", "SET", "STORE_LOCAL", "SET_LOCAL",
    "STORE_GLOBAL", "SET_GLOBAL", "CALL", "DISCARD", "BRANCH_FALSE", "BRANCH_TRUE", "JUMP", "JUMP_VALUE", "RETURN", "COPY", "ALLOCA",
    "STACK_SAVE", "STACK_RESTORE", "FRAME_ADDRESS", "JUMP_INDIRECT", "TAIL_CALL", "X86", "FENCE", "ATOMIC_RMW", "ATOMIC_CAS",
};

static const char* const stream_census_class_names[BUSTER_TYPED_CLASSES] = {
    "VOID", "I8", "U8", "I16", "U16", "I32", "U32", "I64", "U64", "F32", "F64", "F80", "I128", "U128", "VECTOR", "MASK",
};

#define BUSTER_STREAM_CENSUS_LIMITS 8u
static const uint32_t stream_census_limits[BUSTER_STREAM_CENSUS_LIMITS] = { 16, 32, 64, 128, 256, 512, 1024, 2048 };
#define BUSTER_STREAM_CENSUS_BELOW 5u
static const uint32_t stream_census_below[BUSTER_STREAM_CENSUS_BELOW] = { 16, 64, 256, 1024, 4096 };
// The depths a block's start is counted under: 0 to 3, and 4 or more.
#define BUSTER_STREAM_CENSUS_DEPTHS 5u

typedef struct StreamCensus StreamCensus;
struct StreamCensus
{
    uint64_t files;
    uint64_t failures;
    uint64_t functions;
    uint64_t entries;
    uint64_t kinds[BUSTER_TYPED_KINDS];
    uint64_t classes[BUSTER_TYPED_CLASSES];
    // Each function's entries and locals, for the percentiles.
    uint32_t* sizes;
    uint32_t* local_counts;
    uint64_t capacity;
    uint64_t locals;
    uint64_t address_taken;
    uint64_t objects;
    uint64_t parameters;
    uint64_t promotable;
    uint64_t single_definition;
    uint64_t local_reads;
    uint64_t local_stores;
    uint64_t promotable_reads;
    uint64_t promotable_stores;
    uint64_t blocks;
    uint64_t edges;
    uint64_t joins;
    uint64_t depths[BUSTER_STREAM_CENSUS_DEPTHS];
    uint64_t jump_values;
    uint64_t underflows;
    uint32_t deepest;
    uint64_t backward;
    uint64_t headers;
    uint64_t loop_functions;
    uint64_t interval_entries;
    uint64_t irregular;
    uint64_t irregular_functions;
    uint64_t crossing;
    uint64_t stored_locals;
    uint64_t branches;
    uint64_t tests[STREAM_CENSUS_TESTS];
    uint64_t pointer_adds;
    uint64_t pointer_add_constants;
    uint64_t readers[STREAM_CENSUS_READERS];
    uint64_t accesses;
    uint64_t roots[STREAM_CENSUS_ROOTS];
    uint64_t roots_indexed[STREAM_CENSUS_ROOTS];
    uint64_t calls;
    uint64_t calls_indirect;
    uint64_t calls_defined;
    uint64_t calls_variadic;
    uint64_t calls_asm;
    uint64_t callee_sites[BUSTER_STREAM_CENSUS_LIMITS];
    uint64_t callee_entries[BUSTER_STREAM_CENSUS_LIMITS];
    uint64_t single_site;
    uint64_t no_site;
    uint64_t families[STREAM_CENSUS_FAMILIES];
    // The functions with no family of the slice's, and with none but jump tables; and their entries.
    uint64_t scalar_functions;
    uint64_t scalar_entries;
    uint64_t slice_functions;
    uint64_t slice_entries;
    bool print_functions;
};

// A value on the model's stack: what it is, what its address is made of where it is one, whether a PTR_ADD gave it a
// variable index, and whether it is a constant zero.
typedef struct StreamCensusValue StreamCensusValue;
struct StreamCensusValue
{
    uint8_t shape;
    uint8_t root;
    bool indexed;
    bool zero;
};

// A function's scratch, of `count` + 2 entries each.
typedef struct StreamCensusScratch StreamCensusScratch;
struct StreamCensusScratch
{
    uint8_t* leaders;
    uint32_t* predecessors;
    int32_t* known;
    uint32_t* loop_ends;
    uint32_t* edge_sources;
    uint32_t* edge_targets;
    uint32_t* stamps;
    uint8_t* promotable;
    uint32_t* definitions;
    StreamCensusValue* stack;
    uint64_t capacity;
    uint64_t edge_capacity;
    uint64_t local_capacity;
};

static bool stream_census_scratch(StreamCensusScratch* s, uint64_t count, uint64_t edges, uint64_t locals)
{
    bool valid = true;
    if (count + 2 > s->capacity)
    {
        s->capacity = 2 * (count + 2);
        free(s->leaders);
        free(s->predecessors);
        free(s->known);
        free(s->loop_ends);
        free(s->stack);
        s->leaders = malloc(s->capacity);
        s->predecessors = malloc(s->capacity * sizeof(uint32_t));
        s->known = malloc(s->capacity * sizeof(int32_t));
        s->loop_ends = malloc(s->capacity * sizeof(uint32_t));
        s->stack = malloc(s->capacity * sizeof(StreamCensusValue));
        valid = s->leaders != NULL && s->predecessors != NULL && s->known != NULL && s->loop_ends != NULL && s->stack != NULL;
    }
    if (edges + 1 > s->edge_capacity)
    {
        s->edge_capacity = 2 * (edges + 1);
        free(s->edge_sources);
        free(s->edge_targets);
        s->edge_sources = malloc(s->edge_capacity * sizeof(uint32_t));
        s->edge_targets = malloc(s->edge_capacity * sizeof(uint32_t));
        valid = valid && s->edge_sources != NULL && s->edge_targets != NULL;
    }
    if (locals + 1 > s->local_capacity)
    {
        s->local_capacity = 2 * (locals + 1);
        free(s->stamps);
        free(s->promotable);
        free(s->definitions);
        s->stamps = malloc(s->local_capacity * sizeof(uint32_t));
        s->promotable = malloc(s->local_capacity);
        s->definitions = malloc(s->local_capacity * sizeof(uint32_t));
        valid = valid && s->stamps != NULL && s->promotable != NULL && s->definitions != NULL;
    }
    return valid;
}

static void stream_census_scratch_release(StreamCensusScratch* s)
{
    free(s->leaders);
    free(s->predecessors);
    free(s->known);
    free(s->loop_ends);
    free(s->edge_sources);
    free(s->edge_targets);
    free(s->stamps);
    free(s->promotable);
    free(s->definitions);
    free(s->stack);
    *s = (StreamCensusScratch){ 0 };
}

// Whether label `k` of `function` is one the JUMP_INDIRECT at `entry` may reach: its table's, or for a goto * (an entry
// that is no table's jump) one whose address the code takes.
static bool stream_census_label_reached(const Tier0Function* function, uint32_t table, uint32_t k)
{
    const uint32_t owner = function->table_count != 0 && function->label_tables != NULL ? function->label_tables[k] : 0;
    return table != UINT32_MAX ? owner == table + 1 : owner == 0;
}

// The table whose jump the JUMP_INDIRECT at `entry` is, or UINT32_MAX for a goto *.
static uint32_t stream_census_table(const Tier0Function* function, uint32_t entry)
{
    uint32_t table = UINT32_MAX;
    for (uint32_t t = 0; function->table_jumps != NULL && t < function->table_count; t += 1)
    {
        table = function->table_jumps[t] == entry ? t : table;
    }
    return table;
}

static bool stream_census_branch(uint8_t kind)
{
    return kind == BUSTER_TYPED_BRANCH_FALSE || kind == BUSTER_TYPED_BRANCH_TRUE;
}

static bool stream_census_jump(uint8_t kind)
{
    return kind == BUSTER_TYPED_JUMP || kind == BUSTER_TYPED_JUMP_VALUE;
}

// A transfer no entry follows on its own path.
static bool stream_census_terminator(uint8_t kind)
{
    return stream_census_jump(kind) || kind == BUSTER_TYPED_RETURN || kind == BUSTER_TYPED_JUMP_INDIRECT || kind == BUSTER_TYPED_TAIL_CALL;
}

static StreamCensusValue stream_census_pop(StreamCensus* census, StreamCensusScratch* s, uint32_t* depth)
{
    StreamCensusValue value = { .shape = STREAM_CENSUS_UNKNOWN, .root = STREAM_CENSUS_ROOT_BLOCK };
    if (*depth != 0)
    {
        *depth -= 1;
        value = s->stack[*depth];
    }
    else
    {
        census->underflows += 1;
    }
    return value;
}

static void stream_census_push(StreamCensusScratch* s, uint32_t* depth, uint8_t shape, uint8_t root, bool indexed, bool zero)
{
    s->stack[*depth] = (StreamCensusValue){ .shape = shape, .root = root, .indexed = indexed, .zero = zero };
    *depth += 1;
}

// The root an access through `address` counts under.
static uint8_t stream_census_access_root(StreamCensusValue address)
{
    const bool rooted = address.shape == STREAM_CENSUS_ADDRESS || address.shape == STREAM_CENSUS_POINTER || address.shape == STREAM_CENSUS_VALUE;
    return rooted ? address.root : address.shape == STREAM_CENSUS_UNKNOWN ? STREAM_CENSUS_ROOT_BLOCK : STREAM_CENSUS_ROOT_COMPUTED;
}

static void stream_census_access(StreamCensus* census, StreamCensusValue address)
{
    const uint8_t root = stream_census_access_root(address);
    census->accesses += 1;
    census->roots[root] += 1;
    census->roots_indexed[root] += address.indexed;
    census->readers[STREAM_CENSUS_READER_ACCESS] += address.shape == STREAM_CENSUS_POINTER;
}

static int stream_census_compare(const void* left, const void* right)
{
    const uint32_t a = *(const uint32_t*)left;
    const uint32_t b = *(const uint32_t*)right;
    return a < b ? -1 : a > b;
}

static uint32_t stream_census_quantile(const uint32_t* sorted, uint64_t count, uint32_t percent)
{
    const uint64_t index = count * percent / 100;
    return count == 0 ? 0 : sorted[index < count ? index : count - 1];
}

static double stream_census_share(uint64_t part, uint64_t whole)
{
    return whole != 0 ? 100.0 * (double)part / (double)whole : 0.0;
}

// One function's stream, counted into `census`. `defined` gives a symbol the entries of the function the file defines
// at it, plus one (0 for none), and `sites` each such symbol's direct calls so far. Returns false where the scratch
// could not be had.
static bool stream_census_function(StreamCensus* census, StreamCensusScratch* s, const Tier0Function* function, const uint32_t* defined, uint32_t* sites, uint32_t symbol_count,
                                   const uint8_t* name, uint32_t name_length)
{
    const uint32_t count = function->count;
    const uint8_t* kinds = function->kinds;
    const uint8_t* classes = function->classes;
    const uint64_t* values = function->values;
    const uint32_t local_count = function->local_count;
    const uint32_t label_count = function->label_count;
    uint64_t edge_room = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        edge_room += stream_census_branch(kinds[i]) || stream_census_jump(kinds[i]) ? 1 : kinds[i] == BUSTER_TYPED_JUMP_INDIRECT ? label_count : 0;
    }
    const bool valid = stream_census_scratch(s, count, edge_room, local_count);
    if (valid)
    {
        // Leaders, the transfers' edges and each entry's predecessors.
        memset(s->leaders, 0, (uint64_t)count + 2);
        memset(s->predecessors, 0, ((uint64_t)count + 2) * sizeof(uint32_t));
        memset(s->loop_ends, 0, ((uint64_t)count + 2) * sizeof(uint32_t));
        for (uint32_t i = 0; i < count + 2; i += 1)
        {
            s->known[i] = -1;
        }
        s->leaders[0] = 1;
        s->known[0] = 0;
        for (uint32_t k = 0; k < label_count; k += 1)
        {
            const uint32_t entry = function->label_entries[k] <= count ? function->label_entries[k] : count;
            s->leaders[entry] = 1;
            s->known[entry] = 0;
        }
        uint32_t edge_count = 0;
        uint64_t function_edges = 0;
        for (uint32_t i = 0; i < count; i += 1)
        {
            const uint8_t kind = kinds[i];
            const uint32_t target = values[i] <= count ? (uint32_t)values[i] : count;
            if (stream_census_branch(kind) || stream_census_jump(kind))
            {
                s->leaders[target] = 1;
                s->leaders[i + 1] = 1;
                s->predecessors[target] += 1;
                s->edge_sources[edge_count] = i;
                s->edge_targets[edge_count] = target;
                edge_count += 1;
                function_edges += 1;
                if (stream_census_branch(kind))
                {
                    s->predecessors[i + 1] += 1;
                    function_edges += 1;
                }
            }
            else if (kind == BUSTER_TYPED_JUMP_INDIRECT)
            {
                const uint32_t table = stream_census_table(function, i);
                s->leaders[i + 1] = 1;
                for (uint32_t k = 0; k < label_count; k += 1)
                {
                    if (stream_census_label_reached(function, table, k))
                    {
                        const uint32_t entry = function->label_entries[k] <= count ? function->label_entries[k] : count;
                        s->predecessors[entry] += 1;
                        s->edge_sources[edge_count] = i;
                        s->edge_targets[edge_count] = entry;
                        edge_count += 1;
                        function_edges += 1;
                    }
                }
            }
            else if (kind == BUSTER_TYPED_RETURN || kind == BUSTER_TYPED_TAIL_CALL)
            {
                s->leaders[i + 1] = 1;
            }
        }
        // A block that ends without a transfer falls into the next.
        uint32_t function_blocks = 0;
        uint32_t function_joins = 0;
        for (uint32_t i = 0; i < count; i += 1)
        {
            if (i + 1 < count && s->leaders[i + 1] != 0 && !stream_census_terminator(kinds[i]) && !stream_census_branch(kinds[i]))
            {
                s->predecessors[i + 1] += 1;
                function_edges += 1;
            }
        }
        for (uint32_t i = 0; i < count; i += 1)
        {
            function_blocks += s->leaders[i];
            function_joins += s->leaders[i] != 0 && s->predecessors[i] > 1;
        }
        census->blocks += function_blocks;
        census->edges += function_edges;
        census->joins += function_joins;
        // Loops: a header's interval ends at the last transfer at or after it that goes to it.
        uint32_t loops = 0;
        for (uint32_t e = 0; e < edge_count; e += 1)
        {
            const uint32_t source = s->edge_sources[e];
            const uint32_t target = s->edge_targets[e];
            if (source >= target && target < count)
            {
                census->backward += 1;
                loops += s->loop_ends[target] == 0;
                s->loop_ends[target] = s->loop_ends[target] > source + 1 ? s->loop_ends[target] : source + 1;
            }
        }
        census->headers += loops;
        census->loop_functions += loops != 0;
        // The locals: which a pass could promote, and how many definitions each has.
        const uint32_t parameters = function->parameter_count;
        for (uint32_t l = 0; l < local_count; l += 1)
        {
            const bool taken = (function->local_flags[l] & BUSTER_TYPED_LOCAL_ADDRESS_TAKEN) != 0;
            const bool object = function->local_sizes != NULL && function->local_sizes[l] != 0;
            s->promotable[l] = !taken && !object;
            s->definitions[l] = l < parameters ? 1 : 0;
            s->stamps[l] = UINT32_MAX;
            census->address_taken += taken;
            census->objects += object;
            census->promotable += s->promotable[l];
        }
        census->locals += local_count;
        census->parameters += parameters;
        for (uint32_t i = 0; i < count; i += 1)
        {
            const uint8_t kind = kinds[i];
            const bool store = kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_SET_LOCAL;
            const bool read = kind == BUSTER_TYPED_LOCAL;
            const uint32_t local = (store || read) && values[i] < local_count ? (uint32_t)values[i] : UINT32_MAX;
            census->local_stores += store;
            census->local_reads += read;
            if (local != UINT32_MAX && s->promotable[local] != 0)
            {
                census->promotable_stores += store;
                census->promotable_reads += read;
                s->definitions[local] += store;
            }
        }
        for (uint32_t l = 0; l < local_count; l += 1)
        {
            census->single_definition += s->promotable[l] != 0 && s->definitions[l] == 1;
        }
        // Each loop: its entries, the promotable locals stored in it, whether a transfer from outside it lands in it past
        // its header, and the later loops that start in it and end past it.
        uint32_t irregular = 0;
        uint32_t stamp = 0;
        for (uint32_t header = 0; loops != 0 && header < count; header += 1)
        {
            const uint32_t end = s->loop_ends[header];
            if (end != 0)
            {
                census->interval_entries += end - header;
                for (uint32_t i = header; i < end; i += 1)
                {
                    const bool store = kinds[i] == BUSTER_TYPED_STORE_LOCAL || kinds[i] == BUSTER_TYPED_SET_LOCAL;
                    const uint32_t local = store && values[i] < local_count ? (uint32_t)values[i] : UINT32_MAX;
                    if (local != UINT32_MAX && s->promotable[local] != 0 && s->stamps[local] != stamp)
                    {
                        s->stamps[local] = stamp;
                        census->stored_locals += 1;
                    }
                    census->crossing += i > header && s->loop_ends[i] > end;
                }
                stamp += 1;
                bool entered = false;
                for (uint32_t e = 0; !entered && e < edge_count; e += 1)
                {
                    const uint32_t source = s->edge_sources[e];
                    const uint32_t target = s->edge_targets[e];
                    entered = target > header && target < end && (source < header || source >= end);
                }
                irregular += entered;
            }
        }
        census->irregular += irregular;
        census->irregular_functions += irregular != 0;
        // The stack's model: depths where blocks start, what branches test, what addresses are made of.
        uint32_t depth = 0;
        uint32_t deepest = 0;
        uint32_t families = 0;
        for (uint32_t i = 0; i < count; i += 1)
        {
            const uint8_t kind = kinds[i];
            const uint8_t class = classes[i];
            const uint64_t value = values[i];
            census->kinds[kind < BUSTER_TYPED_KINDS ? kind : 0] += 1;
            census->classes[class < BUSTER_TYPED_CLASSES ? class : 0] += 1;
            families |= class == BUSTER_TYPED_CLASS_F80 ? 1u << STREAM_CENSUS_FAMILY_X87 : 0;
            families |= class == BUSTER_TYPED_CLASS_I128 || class == BUSTER_TYPED_CLASS_U128 ? 1u << STREAM_CENSUS_FAMILY_INT128 : 0;
            families |= class == BUSTER_TYPED_CLASS_VECTOR ? 1u << STREAM_CENSUS_FAMILY_VECTORS : 0;
            families |= class == BUSTER_TYPED_CLASS_MASK ? 1u << STREAM_CENSUS_FAMILY_MASKS : 0;
            if (s->leaders[i] != 0)
            {
                if (s->known[i] >= 0)
                {
                    depth = (uint32_t)s->known[i];
                }
                else
                {
                    s->known[i] = (int32_t)depth;
                }
                for (uint32_t d = 0; d < depth; d += 1)
                {
                    s->stack[d] = (StreamCensusValue){ .shape = STREAM_CENSUS_UNKNOWN, .root = STREAM_CENSUS_ROOT_BLOCK };
                }
                census->depths[depth < BUSTER_STREAM_CENSUS_DEPTHS ? depth : BUSTER_STREAM_CENSUS_DEPTHS - 1] += 1;
            }
            const uint32_t target = value <= count ? (uint32_t)value : count;
            switch (kind)
            {
            case BUSTER_TYPED_CONST:
                stream_census_push(s, &depth, STREAM_CENSUS_CONSTANT, STREAM_CENSUS_ROOT_COMPUTED, false, value == 0);
                break;
            case BUSTER_TYPED_LOCAL:
                stream_census_push(s, &depth, STREAM_CENSUS_VALUE, STREAM_CENSUS_ROOT_LOCAL, false, false);
                break;
            case BUSTER_TYPED_LOCAL_ADDRESS:
            {
                const bool object = value < local_count && function->local_sizes != NULL && function->local_sizes[value] != 0;
                stream_census_push(s, &depth, STREAM_CENSUS_ADDRESS, object ? STREAM_CENSUS_ROOT_OBJECT : STREAM_CENSUS_ROOT_SCALAR, false, false);
                break;
            }
            case BUSTER_TYPED_GLOBAL:
                stream_census_push(s, &depth, STREAM_CENSUS_VALUE, STREAM_CENSUS_ROOT_GLOBAL, false, false);
                break;
            case BUSTER_TYPED_GLOBAL_ADDRESS:
                stream_census_push(s, &depth, STREAM_CENSUS_ADDRESS, STREAM_CENSUS_ROOT_SYMBOL, false, false);
                break;
            case BUSTER_TYPED_DUP:
            {
                const StreamCensusValue top = depth != 0 ? s->stack[depth - 1] : (StreamCensusValue){ .shape = STREAM_CENSUS_UNKNOWN, .root = STREAM_CENSUS_ROOT_BLOCK };
                stream_census_push(s, &depth, top.shape, top.root, top.indexed, top.zero);
                break;
            }
            case BUSTER_TYPED_PTR_ADD:
            {
                const StreamCensusValue index = stream_census_pop(census, s, &depth);
                const StreamCensusValue base = stream_census_pop(census, s, &depth);
                const bool rooted = base.shape == STREAM_CENSUS_ADDRESS || base.shape == STREAM_CENSUS_POINTER || base.shape == STREAM_CENSUS_VALUE;
                census->pointer_adds += 1;
                census->pointer_add_constants += index.shape == STREAM_CENSUS_CONSTANT;
                census->readers[STREAM_CENSUS_READER_POINTER] += base.shape == STREAM_CENSUS_POINTER;
                stream_census_push(s, &depth, STREAM_CENSUS_POINTER, rooted ? base.root : STREAM_CENSUS_ROOT_COMPUTED, base.indexed || index.shape != STREAM_CENSUS_CONSTANT, false);
                break;
            }
            case BUSTER_TYPED_LOAD:
            {
                const StreamCensusValue address = stream_census_pop(census, s, &depth);
                stream_census_access(census, address);
                families |= (value & BUSTER_TYPED_ACCESS_ATOMIC) != 0 && class != BUSTER_TYPED_CLASS_VECTOR && class != BUSTER_TYPED_CLASS_MASK ? 1u << STREAM_CENSUS_FAMILY_ATOMICS : 0;
                stream_census_push(s, &depth, STREAM_CENSUS_VALUE, STREAM_CENSUS_ROOT_LOADED, false, false);
                break;
            }
            case BUSTER_TYPED_STORE:
            case BUSTER_TYPED_SET:
            {
                const StreamCensusValue stored = stream_census_pop(census, s, &depth);
                const StreamCensusValue address = stream_census_pop(census, s, &depth);
                stream_census_access(census, address);
                census->readers[STREAM_CENSUS_READER_VALUE] += stored.shape == STREAM_CENSUS_POINTER;
                families |= (value & BUSTER_TYPED_ACCESS_ATOMIC) != 0 && class != BUSTER_TYPED_CLASS_VECTOR && class != BUSTER_TYPED_CLASS_MASK ? 1u << STREAM_CENSUS_FAMILY_ATOMICS : 0;
                if (kind == BUSTER_TYPED_STORE)
                {
                    stream_census_push(s, &depth, STREAM_CENSUS_VALUE, STREAM_CENSUS_ROOT_COMPUTED, false, false);
                }
                break;
            }
            case BUSTER_TYPED_EQ:
            case BUSTER_TYPED_NE:
            case BUSTER_TYPED_LT:
            case BUSTER_TYPED_LE:
            case BUSTER_TYPED_GT:
            case BUSTER_TYPED_GE:
            {
                const StreamCensusValue right = stream_census_pop(census, s, &depth);
                const StreamCensusValue left = stream_census_pop(census, s, &depth);
                census->readers[STREAM_CENSUS_READER_COMPARISON] += (left.shape == STREAM_CENSUS_POINTER) + (right.shape == STREAM_CENSUS_POINTER);
                // A test's root says what it tests: a comparison's truth value (ROOT_LOADED stands for it) or a value.
                const bool truth = left.shape == STREAM_CENSUS_COMPARISON || left.shape == STREAM_CENSUS_TEST;
                const bool test = right.shape == STREAM_CENSUS_CONSTANT && right.zero;
                stream_census_push(s, &depth, test ? STREAM_CENSUS_TEST : STREAM_CENSUS_COMPARISON, truth ? STREAM_CENSUS_ROOT_LOADED : STREAM_CENSUS_ROOT_COMPUTED, false, false);
                break;
            }
            case BUSTER_TYPED_ADD:
            case BUSTER_TYPED_SUB:
            case BUSTER_TYPED_MUL:
            case BUSTER_TYPED_DIV:
            case BUSTER_TYPED_MOD:
            case BUSTER_TYPED_AND:
            case BUSTER_TYPED_OR:
            case BUSTER_TYPED_XOR:
            case BUSTER_TYPED_SHL:
            case BUSTER_TYPED_SHR:
            {
                const StreamCensusValue right = stream_census_pop(census, s, &depth);
                const StreamCensusValue left = stream_census_pop(census, s, &depth);
                census->readers[STREAM_CENSUS_READER_ARITHMETIC] += (left.shape == STREAM_CENSUS_POINTER) + (right.shape == STREAM_CENSUS_POINTER);
                stream_census_push(s, &depth, STREAM_CENSUS_VALUE, STREAM_CENSUS_ROOT_COMPUTED, false, false);
                break;
            }
            case BUSTER_TYPED_NEG:
            case BUSTER_TYPED_NOT:
                stream_census_pop(census, s, &depth);
                stream_census_push(s, &depth, STREAM_CENSUS_VALUE, STREAM_CENSUS_ROOT_COMPUTED, false, false);
                break;
            case BUSTER_TYPED_CONVERT:
            {
                const StreamCensusValue operand = stream_census_pop(census, s, &depth);
                const bool constant = operand.shape == STREAM_CENSUS_CONSTANT;
                census->readers[STREAM_CENSUS_READER_CONVERSION] += operand.shape == STREAM_CENSUS_POINTER;
                stream_census_push(s, &depth, constant ? STREAM_CENSUS_CONSTANT : STREAM_CENSUS_VALUE, operand.shape == STREAM_CENSUS_VALUE ? operand.root : STREAM_CENSUS_ROOT_COMPUTED, false,
                                   constant && operand.zero);
                break;
            }
            case BUSTER_TYPED_STORE_LOCAL:
            case BUSTER_TYPED_STORE_GLOBAL:
            case BUSTER_TYPED_SET_LOCAL:
            case BUSTER_TYPED_SET_GLOBAL:
            {
                const StreamCensusValue stored = stream_census_pop(census, s, &depth);
                census->readers[STREAM_CENSUS_READER_STORED] += stored.shape == STREAM_CENSUS_POINTER;
                if (kind == BUSTER_TYPED_STORE_LOCAL || kind == BUSTER_TYPED_STORE_GLOBAL)
                {
                    stream_census_push(s, &depth, STREAM_CENSUS_VALUE, STREAM_CENSUS_ROOT_COMPUTED, false, false);
                }
                break;
            }
            case BUSTER_TYPED_DISCARD:
            case BUSTER_TYPED_STACK_RESTORE:
                stream_census_pop(census, s, &depth);
                families |= kind == BUSTER_TYPED_STACK_RESTORE ? 1u << STREAM_CENSUS_FAMILY_DYNAMIC_STACK : 0;
                break;
            case BUSTER_TYPED_CALL:
            case BUSTER_TYPED_TAIL_CALL:
            {
                const uint32_t call = value < function->call_count ? (uint32_t)value : UINT32_MAX;
                const uint32_t arguments = call != UINT32_MAX ? function->call_argument_counts[call] : 0;
                const SymbolId callee = call != UINT32_MAX ? function->call_targets[call] : 0;
                const bool placed = call != UINT32_MAX && function->call_asm != NULL && function->call_asm[call] != BUSTER_TIER0_ASM_NO_BLOCK && callee == BUSTER_TIER0_CALL_ASM_TARGET;
                const bool indirect = call != UINT32_MAX && callee == 0;
                const uint32_t body = !placed && !indirect && callee < symbol_count ? defined[callee] : 0;
                for (uint32_t a = 0; a < arguments; a += 1)
                {
                    const StreamCensusValue argument = stream_census_pop(census, s, &depth);
                    census->readers[STREAM_CENSUS_READER_ARGUMENT] += argument.shape == STREAM_CENSUS_POINTER;
                }
                if (indirect)
                {
                    stream_census_pop(census, s, &depth);
                }
                census->calls += 1;
                census->calls_indirect += indirect;
                census->calls_asm += placed;
                census->calls_defined += body != 0;
                census->calls_variadic += call != UINT32_MAX && function->call_variadic != NULL && function->call_variadic[call] != 0;
                if (body != 0 && kind == BUSTER_TYPED_CALL)
                {
                    sites[callee] += 1;
                    for (uint32_t k = 0; k < BUSTER_STREAM_CENSUS_LIMITS; k += 1)
                    {
                        census->callee_sites[k] += body - 1 <= stream_census_limits[k];
                        census->callee_entries[k] += body - 1 <= stream_census_limits[k] ? body - 1 : 0;
                    }
                }
                families |= kind == BUSTER_TYPED_TAIL_CALL ? 1u << STREAM_CENSUS_FAMILY_TAIL_CALLS : 0;
                if (kind == BUSTER_TYPED_CALL && class != BUSTER_TYPED_CLASS_VOID)
                {
                    stream_census_push(s, &depth, STREAM_CENSUS_VALUE, STREAM_CENSUS_ROOT_CALL, false, false);
                }
                break;
            }
            case BUSTER_TYPED_BRANCH_FALSE:
            case BUSTER_TYPED_BRANCH_TRUE:
            {
                const StreamCensusValue tested = stream_census_pop(census, s, &depth);
                const uint32_t test = tested.shape == STREAM_CENSUS_TEST ? (tested.root == STREAM_CENSUS_ROOT_LOADED ? STREAM_CENSUS_TEST_ZERO_COMPARISON : STREAM_CENSUS_TEST_ZERO_VALUE) :
                                      tested.shape == STREAM_CENSUS_COMPARISON ? STREAM_CENSUS_TEST_COMPARISON : STREAM_CENSUS_TEST_OTHER;
                census->branches += 1;
                census->tests[test] += 1;
                s->known[target] = s->known[target] < 0 ? (int32_t)depth : s->known[target];
                break;
            }
            case BUSTER_TYPED_JUMP:
                s->known[target] = s->known[target] < 0 ? (int32_t)depth : s->known[target];
                break;
            case BUSTER_TYPED_JUMP_VALUE:
                // The target finds the arm's value on the stack.
                census->jump_values += 1;
                s->known[target] = s->known[target] < 0 ? (int32_t)depth : s->known[target];
                stream_census_pop(census, s, &depth);
                break;
            case BUSTER_TYPED_RETURN:
                if (class != BUSTER_TYPED_CLASS_VOID)
                {
                    const StreamCensusValue returned = stream_census_pop(census, s, &depth);
                    census->readers[STREAM_CENSUS_READER_RETURN] += returned.shape == STREAM_CENSUS_POINTER;
                }
                break;
            case BUSTER_TYPED_COPY:
                stream_census_pop(census, s, &depth);
                stream_census_pop(census, s, &depth);
                break;
            case BUSTER_TYPED_ALLOCA:
                stream_census_pop(census, s, &depth);
                stream_census_push(s, &depth, STREAM_CENSUS_VALUE, STREAM_CENSUS_ROOT_COMPUTED, false, false);
                families |= 1u << STREAM_CENSUS_FAMILY_DYNAMIC_STACK;
                break;
            case BUSTER_TYPED_STACK_SAVE:
            case BUSTER_TYPED_FRAME_ADDRESS:
                stream_census_push(s, &depth, STREAM_CENSUS_VALUE, STREAM_CENSUS_ROOT_COMPUTED, false, false);
                families |= 1u << STREAM_CENSUS_FAMILY_DYNAMIC_STACK;
                break;
            case BUSTER_TYPED_JUMP_INDIRECT:
                stream_census_pop(census, s, &depth);
                break;
            case BUSTER_TYPED_X86:
            {
                const Tier0Operation* operation = value < function->operation_count ? &function->operations[value] : NULL;
                for (uint32_t a = 0; operation != NULL && a < operation->operand_count; a += 1)
                {
                    stream_census_pop(census, s, &depth);
                }
                if (operation != NULL && operation->result_class != BUSTER_TYPED_CLASS_VOID)
                {
                    stream_census_push(s, &depth, STREAM_CENSUS_VALUE, STREAM_CENSUS_ROOT_COMPUTED, false, false);
                }
                families |= 1u << STREAM_CENSUS_FAMILY_ROWS;
                break;
            }
            case BUSTER_TYPED_FENCE:
                families |= 1u << STREAM_CENSUS_FAMILY_ATOMICS;
                break;
            case BUSTER_TYPED_ATOMIC_RMW:
            case BUSTER_TYPED_ATOMIC_CAS:
                stream_census_pop(census, s, &depth);
                stream_census_pop(census, s, &depth);
                stream_census_push(s, &depth, STREAM_CENSUS_VALUE, STREAM_CENSUS_ROOT_COMPUTED, false, false);
                families |= 1u << STREAM_CENSUS_FAMILY_ATOMICS;
                break;
            default:
                break;
            }
            deepest = depth > deepest ? depth : deepest;
        }
        census->deepest = deepest > census->deepest ? deepest : census->deepest;
        // The families the first slice refuses.
        bool tables = false;
        bool addressed = false;
        for (uint32_t k = 0; k < label_count; k += 1)
        {
            const bool tabled = function->table_count != 0 && function->label_tables != NULL && function->label_tables[k] != 0;
            tables = tables || tabled;
            addressed = addressed || !tabled;
        }
        const bool aggregates = function->result_size != 0 || function->hidden_size != 0 || function->argument_sizes != NULL || function->call_result_objects != NULL;
        families |= aggregates ? 1u << STREAM_CENSUS_FAMILY_AGGREGATES : 0;
        families |= function->int128 ? 1u << STREAM_CENSUS_FAMILY_INT128 : 0;
        families |= function->x87 ? 1u << STREAM_CENSUS_FAMILY_X87 : 0;
        families |= function->vectors ? 1u << STREAM_CENSUS_FAMILY_VECTORS : 0;
        families |= function->masks ? 1u << STREAM_CENSUS_FAMILY_MASKS : 0;
        families |= function->incoming_variadic != NULL ? 1u << STREAM_CENSUS_FAMILY_VARIADIC : 0;
        families |= function->volatiles ? 1u << STREAM_CENSUS_FAMILY_VOLATILES : 0;
        families |= function->segments ? 1u << STREAM_CENSUS_FAMILY_SEGMENTS : 0;
        families |= function->asm_body_count != 0 ? 1u << STREAM_CENSUS_FAMILY_ASM : 0;
        families |= addressed ? 1u << STREAM_CENSUS_FAMILY_LABELS : 0;
        families |= tables ? 1u << STREAM_CENSUS_FAMILY_TABLES : 0;
        families |= function->calls_returns_twice || function->returns_twice ? 1u << STREAM_CENSUS_FAMILY_RETURNS_TWICE : 0;
        families |= function->stack_protector == BUSTER_TIER0_GUARD_ON ? 1u << STREAM_CENSUS_FAMILY_GUARDED : 0;
        for (uint32_t k = 0; k < STREAM_CENSUS_FAMILIES; k += 1)
        {
            census->families[k] += (families >> k) & 1;
        }
        const bool scalar = families == 0;
        const bool slice = (families & ~(1u << STREAM_CENSUS_FAMILY_TABLES)) == 0;
        census->scalar_functions += scalar;
        census->scalar_entries += scalar ? count : 0;
        census->slice_functions += slice;
        census->slice_entries += slice ? count : 0;
        if (census->functions == census->capacity)
        {
            const uint64_t capacity = census->capacity != 0 ? 2 * census->capacity : 4096;
            uint32_t* sizes = realloc(census->sizes, capacity * sizeof(uint32_t));
            uint32_t* local_counts = realloc(census->local_counts, capacity * sizeof(uint32_t));
            census->sizes = sizes != NULL ? sizes : census->sizes;
            census->local_counts = local_counts != NULL ? local_counts : census->local_counts;
            census->capacity = sizes != NULL && local_counts != NULL ? capacity : census->capacity;
        }
        if (census->functions < census->capacity)
        {
            census->sizes[census->functions] = count;
            census->local_counts[census->functions] = local_count;
        }
        census->functions += 1;
        census->entries += count;
        if (census->print_functions || irregular != 0)
        {
            printf("typed-streams-function\tentries=%u\tblocks=%u\tjoins=%u\tloops=%u\tirregular=%u\tlocals=%u\tcalls=%u\tdeepest=%u\tslice=%s\tfamilies=", count, function_blocks,
                   function_joins, loops, irregular, local_count, function->call_count, deepest, scalar ? "scalar" : slice ? "tables" : (families & BUSTER_STREAM_CENSUS_TIER0) != 0 ? "tier0" : "refused");
            bool first = true;
            for (uint32_t k = 0; k < STREAM_CENSUS_FAMILIES; k += 1)
            {
                if (((families >> k) & 1) != 0)
                {
                    printf("%s%s", first ? "" : ",", stream_census_family_names[k]);
                    first = false;
                }
            }
            printf("%s\tname=%.*s\n", first ? "none" : "", (int)name_length, name != NULL ? (const char*)name : "");
        }
    }
    return valid;
}

// File `file`, read with `options` and lowered as -c lowers it, counted into `census`: whether its options could be read.
static bool stream_census_file(StreamCensus* census, StreamCensusScratch* scratch, const char* file, char** options, uint32_t option_count)
{
    static LowerSource source;
    const bool valid = lower_source_open(&source, file, options, option_count);
    CheckCorpusPath* path = &source.path;
    CheckProgramLowered lowered = { 0 };
    const bool lowering = source.prepared && check_program_lower(&lowered, &source.selected.program, true, &path->output_arena, &path->scratch);
    const CheckProgram* program = &source.selected.program;
    const uint32_t bodies = lowering ? program->body_count : 0;
    // Each symbol's function of this file: its entries plus one. And its direct calls.
    uint32_t symbol_count = 0;
    for (uint32_t b = 0; b < bodies; b += 1)
    {
        const SymbolId symbol = check_program_body_symbol(program, b);
        symbol_count = symbol >= symbol_count ? symbol + 1 : symbol_count;
        symbol_count = lowered.functions[b].symbol_count > symbol_count ? lowered.functions[b].symbol_count : symbol_count;
    }
    uint32_t* defined = lowering ? calloc((size_t)symbol_count + 1, sizeof(uint32_t)) : NULL;
    uint32_t* sites = lowering ? calloc((size_t)symbol_count + 1, sizeof(uint32_t)) : NULL;
    bool complete = lowering && defined != NULL && sites != NULL;
    for (uint32_t b = 0; complete && b < bodies; b += 1)
    {
        defined[check_program_body_symbol(program, b)] = lowered.functions[b].count + 1;
    }
    for (uint32_t b = 0; complete && b < bodies; b += 1)
    {
        const uint32_t object = program->bodies[b].object;
        const uint32_t declaration = object < program->object_count ? program->object_declarations[object] : BUSTER_CHECK_NONE;
        const uint32_t name = declaration < source.parser.tokens.count ? source.parser.tokens.names[declaration] : 0;
        complete = stream_census_function(census, scratch, &lowered.functions[b], defined, sites, symbol_count, intern_bytes(&source.identifiers, name), intern_length(&source.identifiers, name));
    }
    for (uint32_t b = 0; complete && b < bodies; b += 1)
    {
        const uint32_t called = sites[check_program_body_symbol(program, b)];
        census->single_site += called == 1;
        census->no_site += called == 0;
    }
    census->files += complete;
    census->failures += valid && !complete;
    if (valid && !complete)
    {
        printf("typed-streams: file=%s failed=\"%s\"\n", file, !source.prepared ? lower_source_failure(&source) : !lowering ? "it couldn't be lowered" : "out of memory");
    }
    free(sites);
    free(defined);
    lower_source_close(&source);
    return valid;
}

static void stream_census_report(StreamCensus* census)
{
    const uint64_t functions = census->functions;
    const uint64_t entries = census->entries;
    printf("typed-streams\tfiles=%" PRIu64 "\tfunctions=%" PRIu64 "\tentries=%" PRIu64 "\n", census->files, functions, entries);
    for (uint32_t k = 0; k < BUSTER_TYPED_KINDS; k += 1)
    {
        if (census->kinds[k] != 0)
        {
            printf("typed-streams-kind\t%s\t%" PRIu64 "\t%.2f%%\n", stream_census_kind_names[k], census->kinds[k], stream_census_share(census->kinds[k], entries));
        }
    }
    for (uint32_t k = 0; k < BUSTER_TYPED_CLASSES; k += 1)
    {
        if (census->classes[k] != 0)
        {
            printf("typed-streams-class\t%s\t%" PRIu64 "\t%.2f%%\n", stream_census_class_names[k], census->classes[k], stream_census_share(census->classes[k], entries));
        }
    }
    const uint64_t listed = functions < census->capacity ? functions : census->capacity;
    qsort(census->sizes, listed, sizeof(uint32_t), stream_census_compare);
    qsort(census->local_counts, listed, sizeof(uint32_t), stream_census_compare);
    printf("typed-streams-sizes\tmedian=%u\tp90=%u\tp99=%u\tmost=%u\n", stream_census_quantile(census->sizes, listed, 50), stream_census_quantile(census->sizes, listed, 90),
           stream_census_quantile(census->sizes, listed, 99), listed != 0 ? census->sizes[listed - 1] : 0);
    for (uint32_t k = 0; k < BUSTER_STREAM_CENSUS_BELOW; k += 1)
    {
        uint64_t below = 0;
        uint64_t below_entries = 0;
        for (uint64_t f = 0; f < listed && census->sizes[f] < stream_census_below[k]; f += 1)
        {
            below += 1;
            below_entries += census->sizes[f];
        }
        printf("typed-streams-below\tentries=%u\tfunctions=%" PRIu64 "\t%.1f%%\ttheir-entries=%.1f%%\n", stream_census_below[k], below, stream_census_share(below, functions),
               stream_census_share(below_entries, entries));
    }
    printf("typed-streams-locals\ttotal=%" PRIu64 "\tmedian=%u\tp90=%u\tp99=%u\tmost=%u\tparameters=%" PRIu64 "\taddress-taken=%" PRIu64 "\tobjects=%" PRIu64 "\tpromotable=%" PRIu64
           "\tsingle-definition=%" PRIu64 "\t%.1f%%\treads=%" PRIu64 "\tstores=%" PRIu64 "\tpromotable-reads=%" PRIu64 "\tpromotable-stores=%" PRIu64 "\n",
           census->locals, stream_census_quantile(census->local_counts, listed, 50), stream_census_quantile(census->local_counts, listed, 90),
           stream_census_quantile(census->local_counts, listed, 99), listed != 0 ? census->local_counts[listed - 1] : 0, census->parameters, census->address_taken, census->objects,
           census->promotable, census->single_definition, stream_census_share(census->single_definition, census->promotable), census->local_reads, census->local_stores,
           census->promotable_reads, census->promotable_stores);
    printf("typed-streams-blocks\tblocks=%" PRIu64 "\tedges=%" PRIu64 "\tjoins=%" PRIu64 "\t%.1f%%\tjump-values=%" PRIu64 "\tdeepest=%u\tunderflows=%" PRIu64, census->blocks, census->edges,
           census->joins, stream_census_share(census->joins, census->blocks), census->jump_values, census->deepest, census->underflows);
    for (uint32_t d = 0; d < BUSTER_STREAM_CENSUS_DEPTHS; d += 1)
    {
        printf("\tstarts-at-depth-%u%s=%" PRIu64, d, d + 1 == BUSTER_STREAM_CENSUS_DEPTHS ? "-or-more" : "", census->depths[d]);
    }
    printf("\n");
    printf("typed-streams-loops\tbackward-transfers=%" PRIu64 "\theaders=%" PRIu64 "\tfunctions=%" PRIu64 "\tinterval-entries=%" PRIu64 "\tirregular=%" PRIu64
           "\tirregular-functions=%" PRIu64 "\tcrossing=%" PRIu64 "\tstored-promotable-locals=%" PRIu64 "\n",
           census->backward, census->headers, census->loop_functions, census->interval_entries, census->irregular, census->irregular_functions, census->crossing, census->stored_locals);
    for (uint32_t k = 0; k < STREAM_CENSUS_TESTS; k += 1)
    {
        printf("typed-streams-branch\t%s\t%" PRIu64 "\t%.1f%%\n", stream_census_test_names[k], census->tests[k], stream_census_share(census->tests[k], census->branches));
    }
    printf("typed-streams-pointer-adds\ttotal=%" PRIu64 "\tconstant-second-operand=%" PRIu64 "\t%.1f%%\n", census->pointer_adds, census->pointer_add_constants,
           stream_census_share(census->pointer_add_constants, census->pointer_adds));
    uint64_t read = 0;
    for (uint32_t k = 0; k < STREAM_CENSUS_READERS; k += 1)
    {
        read += census->readers[k];
    }
    for (uint32_t k = 0; k < STREAM_CENSUS_READERS; k += 1)
    {
        printf("typed-streams-pointer-add-reader\t%s\t%" PRIu64 "\t%.1f%%\n", stream_census_reader_names[k], census->readers[k], stream_census_share(census->readers[k], read));
    }
    for (uint32_t k = 0; k < STREAM_CENSUS_ROOTS; k += 1)
    {
        printf("typed-streams-access-root\t%s\t%" PRIu64 "\t%.1f%%\tvariable-index=%" PRIu64 "\n", stream_census_root_names[k], census->roots[k],
               stream_census_share(census->roots[k], census->accesses), census->roots_indexed[k]);
    }
    printf("typed-streams-calls\ttotal=%" PRIu64 "\tindirect=%" PRIu64 "\tdefined-in-the-file=%" PRIu64 "\t%.1f%%\tvariadic=%" PRIu64 "\tasm-bodies=%" PRIu64 "\tfunctions-called-once=%" PRIu64
           "\tfunctions-never-called=%" PRIu64 "\n",
           census->calls, census->calls_indirect, census->calls_defined, stream_census_share(census->calls_defined, census->calls), census->calls_variadic, census->calls_asm,
           census->single_site, census->no_site);
    for (uint32_t k = 0; k < BUSTER_STREAM_CENSUS_LIMITS; k += 1)
    {
        printf("typed-streams-callee\tat-most=%u\tsites=%" PRIu64 "\tentries-to-read=%" PRIu64 "\t%.1f%%\n", stream_census_limits[k], census->callee_sites[k], census->callee_entries[k],
               stream_census_share(census->callee_entries[k], entries));
    }
    for (uint32_t k = 0; k < STREAM_CENSUS_FAMILIES; k += 1)
    {
        printf("typed-streams-family\t%s\t%" PRIu64 "\n", stream_census_family_names[k], census->families[k]);
    }
    printf("typed-streams-slice\tscalar-functions=%" PRIu64 "\t%.1f%%\ttheir-entries=%" PRIu64 "\t%.1f%%\twith-jump-tables=%" PRIu64 "\t%.1f%%\ttheir-entries=%" PRIu64 "\t%.1f%%\n",
           census->scalar_functions, stream_census_share(census->scalar_functions, functions), census->scalar_entries, stream_census_share(census->scalar_entries, entries),
           census->slice_functions, stream_census_share(census->slice_functions, functions), census->slice_entries, stream_census_share(census->slice_entries, entries));
}

static int run_typed_stream_census(int count, char** arguments)
{
    char** options = calloc((size_t)count + 1, sizeof(char*));
    char** files = calloc((size_t)count + 1, sizeof(char*));
    uint32_t option_count = 0;
    uint32_t file_count = 0;
    StreamCensus census = { 0 };
    StreamCensusScratch scratch = { 0 };
    bool valid = options != NULL && files != NULL;
    for (int i = 0; valid && i < count; i += 1)
    {
        if (strcmp(arguments[i], "--functions") == 0)
        {
            census.print_functions = true;
        }
        else if (strcmp(arguments[i], "--no-default-config") == 0)
        {
            // Clang's option, which the corpora's command lines take: nothing for pp_parse_options to read.
        }
        else if (arguments[i][0] != '-')
        {
            files[file_count++] = arguments[i];
        }
        else
        {
            options[option_count++] = arguments[i];
            if (pp_option_takes_value(arguments[i]))
            {
                valid = i + 1 < count;
                options[option_count++] = valid ? arguments[++i] : NULL;
            }
        }
    }
    valid = valid && file_count != 0;
    for (uint32_t i = 0; valid && i < file_count; i += 1)
    {
        valid = stream_census_file(&census, &scratch, files[i], options, option_count);
        fflush(stdout);
    }
    if (valid)
    {
        stream_census_report(&census);
    }
    else
    {
        fprintf(stderr, "usage: compiler measure-typed-streams [--functions] [preprocessor options] file...\n");
    }
    stream_census_scratch_release(&scratch);
    free(census.sizes);
    free(census.local_counts);
    free(files);
    free(options);
    return valid && census.failures == 0 && census.files != 0 ? 0 : 1;
}

#endif
