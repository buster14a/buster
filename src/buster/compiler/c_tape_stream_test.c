// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// test-tape-stream (#4191, step 3 of #3817): the typed streams the tape path's stream variant writes
// (c_tape_stream.c), against the lowering's, function by function. Include after ir_source_test.c (ir_source_prepare,
// the lowering's streams of a file as -c prepares it) and c_checker_driver.c (the driver's command, which makes the tape
// path's request and hands a unit's streams to check_driver_tape_streams).
//
//   build/compiler test-tape-stream [--print NAME] [--lowered] [--refusals] [--fault N] [--expect-taken N] [options] file...
//
// Each file is compiled twice in this process: by the full pipeline up to its typed streams (ir_source_prepare), and by
// the tape path's stream variant through the driver's own -c command, which gives the unit's functions as the
// hand-over's columns (CTapeStreamUnit, c_tape.h). A function the variant took is made a Tier0Function over the same
// columns (tape_stream_function: the ABI rows a scalar signature has, made here from its classes), which must pass
// tier0_validate, and is then written as text beside the lowering's function of the same name: every entry, the locals,
// the calls and the ABI rows, with symbols by name. The two texts must be equal. A function the variant refused is
// counted by its reason and left to the lowering; one the lowering didn't select (unreferenced) is counted too.
//
// --print NAME writes both texts of the function NAME. --lowered writes the lowering's text of every function and
// compares nothing. --refusals writes each refused function with its reason, each taken one the lowering didn't select
// and each of the lowering's the variant gave no record of. --expect-taken N fails where fewer than N functions were
// equal to the lowering's in all (a run that compares nothing passes nothing). --fault N changes every taken function's
// stream before the comparison (an entry's value, kind or class, by N and the function's number), and each must then
// be found: the command's negative control. A test outside the compile path, with no vector path of its own.

static const char* const tape_stream_kind_names[BUSTER_TYPED_KINDS] = {
    [BUSTER_TYPED_NONE] = "NONE",
    [BUSTER_TYPED_CONST] = "CONST",
    [BUSTER_TYPED_LOCAL] = "LOCAL",
    [BUSTER_TYPED_LOCAL_ADDRESS] = "LOCAL_ADDRESS",
    [BUSTER_TYPED_GLOBAL] = "GLOBAL",
    [BUSTER_TYPED_GLOBAL_ADDRESS] = "GLOBAL_ADDRESS",
    [BUSTER_TYPED_DUP] = "DUP",
    [BUSTER_TYPED_NEG] = "NEG",
    [BUSTER_TYPED_NOT] = "NOT",
    [BUSTER_TYPED_CONVERT] = "CONVERT",
    [BUSTER_TYPED_LOAD] = "LOAD",
    [BUSTER_TYPED_ADD] = "ADD",
    [BUSTER_TYPED_SUB] = "SUB",
    [BUSTER_TYPED_MUL] = "MUL",
    [BUSTER_TYPED_DIV] = "DIV",
    [BUSTER_TYPED_MOD] = "MOD",
    [BUSTER_TYPED_AND] = "AND",
    [BUSTER_TYPED_OR] = "OR",
    [BUSTER_TYPED_XOR] = "XOR",
    [BUSTER_TYPED_SHL] = "SHL",
    [BUSTER_TYPED_SHR] = "SHR",
    [BUSTER_TYPED_PTR_ADD] = "PTR_ADD",
    [BUSTER_TYPED_EQ] = "EQ",
    [BUSTER_TYPED_NE] = "NE",
    [BUSTER_TYPED_LT] = "LT",
    [BUSTER_TYPED_LE] = "LE",
    [BUSTER_TYPED_GT] = "GT",
    [BUSTER_TYPED_GE] = "GE",
    [BUSTER_TYPED_STORE] = "STORE",
    [BUSTER_TYPED_SET] = "SET",
    [BUSTER_TYPED_STORE_LOCAL] = "STORE_LOCAL",
    [BUSTER_TYPED_SET_LOCAL] = "SET_LOCAL",
    [BUSTER_TYPED_STORE_GLOBAL] = "STORE_GLOBAL",
    [BUSTER_TYPED_SET_GLOBAL] = "SET_GLOBAL",
    [BUSTER_TYPED_CALL] = "CALL",
    [BUSTER_TYPED_DISCARD] = "DISCARD",
    [BUSTER_TYPED_BRANCH_FALSE] = "BRANCH_FALSE",
    [BUSTER_TYPED_BRANCH_TRUE] = "BRANCH_TRUE",
    [BUSTER_TYPED_JUMP] = "JUMP",
    [BUSTER_TYPED_JUMP_VALUE] = "JUMP_VALUE",
    [BUSTER_TYPED_RETURN] = "RETURN",
    [BUSTER_TYPED_COPY] = "COPY",
    [BUSTER_TYPED_ALLOCA] = "ALLOCA",
    [BUSTER_TYPED_STACK_SAVE] = "STACK_SAVE",
    [BUSTER_TYPED_STACK_RESTORE] = "STACK_RESTORE",
    [BUSTER_TYPED_FRAME_ADDRESS] = "FRAME_ADDRESS",
    [BUSTER_TYPED_JUMP_INDIRECT] = "JUMP_INDIRECT",
    [BUSTER_TYPED_TAIL_CALL] = "TAIL_CALL",
    [BUSTER_TYPED_X86] = "X86",
    [BUSTER_TYPED_FENCE] = "FENCE",
    [BUSTER_TYPED_ATOMIC_RMW] = "ATOMIC_RMW",
    [BUSTER_TYPED_ATOMIC_CAS] = "ATOMIC_CAS",
};

static const char* const tape_stream_class_names[16] = {
    "VOID", "I8", "U8", "I16", "U16", "I32", "U32", "I64", "U64", "F32", "F64", "F80", "I128", "U128", "VECTOR", "MASK",
};

// The hand-over's numbers are the typed stream's: the tape path's unit writes them without typed_stream.h.
_Static_assert(BUSTER_C_TAPE_TYPED_CONST == BUSTER_TYPED_CONST && BUSTER_C_TAPE_TYPED_LOCAL == BUSTER_TYPED_LOCAL && BUSTER_C_TAPE_TYPED_GLOBAL == BUSTER_TYPED_GLOBAL &&
               BUSTER_C_TAPE_TYPED_GLOBAL_ADDRESS == BUSTER_TYPED_GLOBAL_ADDRESS && BUSTER_C_TAPE_TYPED_DUP == BUSTER_TYPED_DUP && BUSTER_C_TAPE_TYPED_NEG == BUSTER_TYPED_NEG &&
               BUSTER_C_TAPE_TYPED_NOT == BUSTER_TYPED_NOT && BUSTER_C_TAPE_TYPED_CONVERT == BUSTER_TYPED_CONVERT && BUSTER_C_TAPE_TYPED_ADD == BUSTER_TYPED_ADD &&
               BUSTER_C_TAPE_TYPED_SUB == BUSTER_TYPED_SUB && BUSTER_C_TAPE_TYPED_MUL == BUSTER_TYPED_MUL && BUSTER_C_TAPE_TYPED_DIV == BUSTER_TYPED_DIV &&
               BUSTER_C_TAPE_TYPED_MOD == BUSTER_TYPED_MOD && BUSTER_C_TAPE_TYPED_AND == BUSTER_TYPED_AND && BUSTER_C_TAPE_TYPED_OR == BUSTER_TYPED_OR &&
               BUSTER_C_TAPE_TYPED_XOR == BUSTER_TYPED_XOR && BUSTER_C_TAPE_TYPED_SHL == BUSTER_TYPED_SHL && BUSTER_C_TAPE_TYPED_SHR == BUSTER_TYPED_SHR,
               "the tape path's stream kinds are the typed stream's");
_Static_assert(BUSTER_C_TAPE_TYPED_EQ == BUSTER_TYPED_EQ && BUSTER_C_TAPE_TYPED_NE == BUSTER_TYPED_NE && BUSTER_C_TAPE_TYPED_LT == BUSTER_TYPED_LT && BUSTER_C_TAPE_TYPED_LE == BUSTER_TYPED_LE &&
               BUSTER_C_TAPE_TYPED_GT == BUSTER_TYPED_GT && BUSTER_C_TAPE_TYPED_GE == BUSTER_TYPED_GE && BUSTER_C_TAPE_TYPED_STORE_LOCAL == BUSTER_TYPED_STORE_LOCAL &&
               BUSTER_C_TAPE_TYPED_SET_LOCAL == BUSTER_TYPED_SET_LOCAL && BUSTER_C_TAPE_TYPED_STORE_GLOBAL == BUSTER_TYPED_STORE_GLOBAL &&
               BUSTER_C_TAPE_TYPED_SET_GLOBAL == BUSTER_TYPED_SET_GLOBAL && BUSTER_C_TAPE_TYPED_CALL == BUSTER_TYPED_CALL && BUSTER_C_TAPE_TYPED_DISCARD == BUSTER_TYPED_DISCARD &&
               BUSTER_C_TAPE_TYPED_RETURN == BUSTER_TYPED_RETURN && BUSTER_C_TAPE_TYPED_BRANCH_FALSE == BUSTER_TYPED_BRANCH_FALSE &&
               BUSTER_C_TAPE_TYPED_BRANCH_TRUE == BUSTER_TYPED_BRANCH_TRUE && BUSTER_C_TAPE_TYPED_JUMP == BUSTER_TYPED_JUMP && BUSTER_C_TAPE_TYPED_JUMP_VALUE == BUSTER_TYPED_JUMP_VALUE,
               "the tape path's stream kinds are the typed stream's");
_Static_assert(BUSTER_C_TAPE_TYPED_CLASS_VOID == BUSTER_TYPED_CLASS_VOID && BUSTER_C_TAPE_TYPED_CLASS_I8 == BUSTER_TYPED_CLASS_I8 && BUSTER_C_TAPE_TYPED_CLASS_U8 == BUSTER_TYPED_CLASS_U8 &&
               BUSTER_C_TAPE_TYPED_CLASS_I16 == BUSTER_TYPED_CLASS_I16 && BUSTER_C_TAPE_TYPED_CLASS_U16 == BUSTER_TYPED_CLASS_U16 && BUSTER_C_TAPE_TYPED_CLASS_I32 == BUSTER_TYPED_CLASS_I32 &&
               BUSTER_C_TAPE_TYPED_CLASS_U32 == BUSTER_TYPED_CLASS_U32 && BUSTER_C_TAPE_TYPED_CLASS_I64 == BUSTER_TYPED_CLASS_I64 && BUSTER_C_TAPE_TYPED_CLASS_U64 == BUSTER_TYPED_CLASS_U64,
               "the tape path's stream classes are the typed stream's");
_Static_assert(BUSTER_C_TAPE_TYPED_LOCAL_ADDRESS == BUSTER_TYPED_LOCAL_ADDRESS && BUSTER_C_TAPE_TYPED_LOAD == BUSTER_TYPED_LOAD && BUSTER_C_TAPE_TYPED_PTR_ADD == BUSTER_TYPED_PTR_ADD &&
               BUSTER_C_TAPE_TYPED_STORE == BUSTER_TYPED_STORE && BUSTER_C_TAPE_TYPED_SET == BUSTER_TYPED_SET && BUSTER_C_TAPE_TYPED_LOCAL_ADDRESS_TAKEN == BUSTER_TYPED_LOCAL_ADDRESS_TAKEN,
               "the tape path's stream kinds are the typed stream's");

// A function's symbols by name, for its text: the lowering's are its link's, the tape's its unit's.
typedef struct TapeStreamNames TapeStreamNames;
struct TapeStreamNames
{
    const Link* link;
    const CTapeStreamUnit* unit;
};

static void tape_stream_print_symbol(FILE* out, const TapeStreamNames* names, uint64_t symbol)
{
    if (names->link != NULL && symbol < names->link->symbols.count)
    {
        const NameId name = names->link->symbols.name[symbol];
        fprintf(out, "%.*s", (int)names->link->names.length[name], (const char*)names->link->names.bytes[name]);
    }
    else if (names->unit != NULL && symbol != 0 && symbol < names->unit->symbol_count)
    {
        fprintf(out, "%.*s", (int)names->unit->symbol_name_lengths[symbol], (const char*)names->unit->symbol_names[symbol]);
    }
    else
    {
        fprintf(out, "?%" PRIu64, symbol);
    }
}

// How the function reaches a symbol, where that isn't directly (the column's absence is every symbol directly).
static void tape_stream_print_access(FILE* out, const Tier0Function* function, uint64_t symbol)
{
    const uint32_t access = function->symbol_access != NULL && symbol < function->symbol_count ? function->symbol_access[symbol] : (uint32_t)BUSTER_TIER0_ACCESS_DIRECT;
    if (access != BUSTER_TIER0_ACCESS_DIRECT)
    {
        fprintf(out, " access=%u", access);
    }
}

static void tape_stream_print_location(FILE* out, AbiLocation location)
{
    fprintf(out, "kind=%u flags=%#x registers=%u,%u stack=%u", location.kind, location.flags, location.registers[0], location.registers[1], location.stack_offset);
}

static void tape_stream_print_return(FILE* out, AbiReturn result)
{
    fprintf(out, "kind=%u flags=%#x part=%u registers=%u,%u,%u,%u pop=%u", result.kind, result.flags, result.part_bytes, result.registers[0], result.registers[1],
            result.registers[2], result.registers[3], result.callee_pop_slots);
}

// A function's text: what the comparison holds equal. Every part a scalar function's stream has is written, and every
// optional part by its presence, so that a function with a part the tape's stream doesn't give differs by a line.
static void tape_stream_print(FILE* out, const Tier0Function* function, const TapeStreamNames* names)
{
    fprintf(out, "locals %u parameters %u\n", function->local_count, function->parameter_count);
    for (uint32_t l = 0; l < function->local_count; l += 1)
    {
        fprintf(out, "  local %u %s flags=%#x", l, tape_stream_class_names[function->local_classes[l] & 15u], function->local_flags[l]);
        if (function->local_sizes != NULL)
        {
            fprintf(out, " size=%u align=%u", function->local_sizes[l], function->local_alignments != NULL ? function->local_alignments[l] : 0u);
        }
        if (l < function->parameter_count)
        {
            fprintf(out, " at ");
            tape_stream_print_location(out, function->parameters[l]);
        }
        fprintf(out, "\n");
    }
    fprintf(out, "result ");
    tape_stream_print_return(out, function->result);
    fprintf(out, "\n");
    for (uint32_t c = 0; c < function->call_count; c += 1)
    {
        fprintf(out, "  call %u ", c);
        if (function->call_targets[c] != 0)
        {
            tape_stream_print_symbol(out, names, function->call_targets[c]);
            tape_stream_print_access(out, function, function->call_targets[c]);
        }
        else
        {
            fprintf(out, "(indirect)");
        }
        fprintf(out, " first=%u arguments=%u variadic=%u stack=%u align=%u integer=%u vector=%u flags=%#x result ", function->call_first[c], function->call_argument_counts[c],
                function->call_variadic[c], function->calls[c].stack_bytes, function->calls[c].stack_alignment_log2, function->calls[c].integer_registers,
                function->calls[c].vector_registers, function->calls[c].flags);
        tape_stream_print_return(out, function->calls[c].result);
        fprintf(out, "\n");
        for (uint32_t a = 0; a < function->call_argument_counts[c]; a += 1)
        {
            const uint32_t at = function->call_first[c] + a;
            fprintf(out, "    argument %u %s at ", a, tape_stream_class_names[function->argument_classes[at] & 15u]);
            tape_stream_print_location(out, function->argument_locations[at]);
            if (function->argument_sizes != NULL)
            {
                fprintf(out, " size=%u", function->argument_sizes[at]);
            }
            fprintf(out, "\n");
        }
    }
    // The optional parts, by presence: none of them is a straight-line scalar function's. (How each symbol is reached
    // is written at the entries that name it.)
    fprintf(out, "parts%s%s%s%s%s%s%s%s%s%s%s%s%s%s\n", function->predictable_branches != NULL ? " predictable-branches" : "", function->incoming_variadic != NULL ? " variadic" : "",
            function->call_result_objects != NULL ? " result-objects" : "", function->x87_constants != NULL ? " x87-constants" : "",
            function->vector_constants != NULL ? " vector-constants" : "", function->operations != NULL ? " operations" : "", function->call_asm != NULL ? " asm" : "",
            function->label_entries != NULL ? " labels" : "", function->table_jumps != NULL ? " tables" : "", function->call_tails != NULL ? " tails" : "",
            function->call_noreturn != NULL ? " noreturn" : "", function->lifetime_entries != NULL ? " lifetimes" : "", function->twice_symbols != NULL ? " twice" : "",
            function->call_avx512_ocl != NULL ? " ocl" : "");
    fprintf(out, "flags result-size=%u hidden=%u x87=%u int128=%u vectors=%u masks=%u segments=%u volatiles=%u vector-bytes=%u frame-pointer=%u probe=%u protector=%u "
                 "branch-tracking=%u interrupt=%u realign=%u avx=%u avx512f=%u zero-upper=%u returns-twice=%u\n",
            function->result_size, function->hidden_size, function->x87, function->int128, function->vectors, function->masks, function->segments, function->volatiles,
            function->vector_bytes, function->frame_pointer, function->probe_stack, function->stack_protector, function->branch_tracking, function->interrupt,
            function->realign_stack, function->avx, function->avx512f, function->zero_upper, function->returns_twice);
    fprintf(out, "more calls-twice=%u unwind-init=%u eh-return=%u pool-x87=%u entry-records=%u choice-requests=%u context-registers=%#x asynchronous=%u swift-error=%u swift-async=%u "
                 "preserve=%#x,%#x,%u,%u hidden-alignment=%u hidden-copy=",
            function->calls_returns_twice, function->unwind_init, function->eh_return, function->pool_x87_constants, function->entry_records, function->choice_requests,
            function->context_call_registers, function->asynchronous_calls, function->swift_error_parameter, function->swift_async_context, function->preserve_general,
            function->preserve_vectors, function->preserve_vector_bytes, function->preserve_mask_bytes, function->hidden_alignment);
    if (function->hidden_copy != 0)
    {
        tape_stream_print_symbol(out, names, function->hidden_copy);
    }
    fprintf(out, " stack-check-fail=");
    if (function->stack_check_fail != 0)
    {
        tape_stream_print_symbol(out, names, function->stack_check_fail);
    }
    fprintf(out, "\ncounts ocl=%u x87=%u vector-constants=%u operations=%u asm=%u labels=%u tables=%u lifetimes=%u twice=%u\n", function->call_avx512_ocl_count, function->x87_constant_count,
            function->vector_constant_count, function->operation_count, function->asm_body_count, function->label_count, function->table_count, function->lifetime_count,
            function->twice_symbol_count);
    for (uint32_t i = 0; i < function->count; i += 1)
    {
        const uint32_t kind = function->kinds[i];
        const uint64_t value = function->values[i];
        fprintf(out, "%5u %-14s %-4s ", i, kind < BUSTER_TYPED_KINDS ? tape_stream_kind_names[kind] : "?", tape_stream_class_names[function->classes[i] & 15u]);
        if (kind == BUSTER_TYPED_GLOBAL || kind == BUSTER_TYPED_GLOBAL_ADDRESS || kind == BUSTER_TYPED_STORE_GLOBAL || kind == BUSTER_TYPED_SET_GLOBAL)
        {
            tape_stream_print_symbol(out, names, value);
            tape_stream_print_access(out, function, value);
        }
        else if (kind == BUSTER_TYPED_CALL && value < function->call_count && function->call_targets[value] != 0)
        {
            fprintf(out, "%" PRIu64 " ", value);
            tape_stream_print_symbol(out, names, function->call_targets[value]);
        }
        else
        {
            fprintf(out, "%" PRId64, (int64_t)value);
        }
        if ((function->classes[i] & ~15u) != 0)
        {
            fprintf(out, " class-bits=%#x", function->classes[i] >> 4);
        }
        fprintf(out, "\n");
    }
}

// The function's text in memory, for the comparison (the caller frees it).
static char* tape_stream_text(const Tier0Function* function, const TapeStreamNames* names)
{
    char* text = NULL;
    size_t length = 0;
    FILE* const out = open_memstream(&text, &length);
    if (out != NULL)
    {
        tape_stream_print(out, function, names);
        fclose(out);
    }
    return text;
}

#define BUSTER_TAPE_STREAM_NO_REGISTER 0xffu

// A scalar's place among a signature's arguments: the next of the six integer registers, or the next eightbyte of the
// stack; a class narrower than int extended by its signedness. (An integer or a pointer: this slice's classes.)
static AbiLocation tape_stream_location(uint32_t cls, uint32_t* integers, uint32_t* stack)
{
    static const uint8_t registers[6] = { X86_REGISTER_RDI, X86_REGISTER_RSI, X86_REGISTER_RDX, X86_REGISTER_RCX, X86_REGISTER_R8, X86_REGISTER_R9 };
    const uint8_t flags = cls == BUSTER_TYPED_CLASS_I8 || cls == BUSTER_TYPED_CLASS_I16 ? BUSTER_ABI_FLAG_SIGN :
                          cls == BUSTER_TYPED_CLASS_U8 || cls == BUSTER_TYPED_CLASS_U16 ? BUSTER_ABI_FLAG_ZERO : 0;
    AbiLocation location = { .flags = flags, .registers = { BUSTER_TAPE_STREAM_NO_REGISTER, BUSTER_TAPE_STREAM_NO_REGISTER } };
    if (*integers < 6u)
    {
        location.kind = BUSTER_ABI_LOCATION_REGISTERS;
        location.registers[0] = registers[*integers];
        *integers += 1u;
    }
    else
    {
        location.kind = BUSTER_ABI_LOCATION_STACK;
        location.stack_offset = *stack;
        *stack += 8u;
    }
    return location;
}

static AbiReturn tape_stream_return(uint32_t cls)
{
    AbiReturn result = { .kind = BUSTER_ABI_RESULT_IGNORE, .registers = { BUSTER_TAPE_STREAM_NO_REGISTER, BUSTER_TAPE_STREAM_NO_REGISTER, BUSTER_TAPE_STREAM_NO_REGISTER,
                                                                         BUSTER_TAPE_STREAM_NO_REGISTER } };
    if (cls != BUSTER_TYPED_CLASS_VOID)
    {
        result.kind = BUSTER_ABI_RESULT_REGISTERS;
        result.flags = cls == BUSTER_TYPED_CLASS_I8 || cls == BUSTER_TYPED_CLASS_I16 ? BUSTER_ABI_FLAG_SIGN :
                       cls == BUSTER_TYPED_CLASS_U8 || cls == BUSTER_TYPED_CLASS_U16 ? BUSTER_ABI_FLAG_ZERO : 0;
        result.part_bytes = 8;
        result.registers[0] = X86_REGISTER_RAX;
    }
    return result;
}

// What the hand-over's reader takes from the command and not from the unit (#4191): the options as the driver reads them
// (check_request_parse), from which the full pipeline makes its program's (check_request_program_options). Whether the
// code may go into a shared library (-fPIC's and -fpic's alone: the tape path's own position-independent code is
// -fPIE's too), which decides how a symbol is reached; and whether the target has AVX and AVX-512F (Tier0Function.avx
// and avx512f). The options that set a function's other flags (the frame pointer, the stack's probes and protector,
// CET's branch tracking, the patchable entries and -fvisibility=) are ones whose units the tape path leaves today.
typedef struct TapeStreamOptions TapeStreamOptions;
struct TapeStreamOptions
{
    bool pic;
    bool avx;
    bool avx512f;
};

// False where the options aren't a request the driver takes for `file`.
static bool tape_stream_options(TapeStreamOptions* result, const char* file, char** flags, uint32_t flag_count, Arena* arena)
{
    PPOptions options;
    CheckRequestRefusal refusal;
    const char* input = NULL;
    const bool read = check_request_parse(&options, &refusal, &input, file, flags, flag_count, CHECK_REQUEST_CODE_OBJECT, arena);
    *result = (TapeStreamOptions){
        .pic = read && (options.predefines.pic == BUSTER_PREDEFINES_PIC_BIG || options.predefines.pic == BUSTER_PREDEFINES_PIC_SMALL),
        .avx = read && (options.target.features & BUSTER_X86_FEATURE(AVX)) != 0,
        .avx512f = read && (options.target.features & BUSTER_X86_FEATURE(AVX512F)) != 0,
    };
    return read;
}

// The reader's answer to the sink (CTapeStreamReader.lowered_call): the library functions a direct call of which the
// lowering doesn't write as a CALL entry alone. It computes the absolute values', the extremes', the sign copies' and
// the memory functions' calls inline (cbuiltin_library_plain_folds' computed rows; a fold alone needs a constant string,
// which the sink doesn't write yet), and it marks the caller of a function that returns twice by its name
// (check_lower_twice_entries).
static bool tape_stream_lowered_call(void* context, const uint8_t* name, uint32_t length)
{
    (void)context;
    const uint32_t fold = cbuiltin_library_plain_fold((const char*)name, length);
    bool result = fold != BUSTER_CBUILTIN_LIBRARY_PLAIN_FOLDS && cbuiltin_library_plain_folds[fold].computed != CBUILTIN_LIBRARY_COMPUTED_NONE;
    for (uint32_t k = 0; !result && k < BUSTER_CHECK_LOWER_TWICE_NAMES; k += 1)
    {
        result = check_lower_twice_entries[k].length == length && memcmp(check_lower_twice_entries[k].name, name, length) == 0;
    }
    return result;
}

// How code reaches each of the unit's symbols (Tier0Function.symbol_access), from the hand-over's linkage, as the
// emission decides it for the lowering's (check_program_object_access): the unit's own (what it defines, and whatever
// has internal linkage) directly, but in -fPIC's code one another module may preempt (external linkage and default
// visibility); anything else through its GOT slot, a hidden symbol the unit doesn't define too. A thread-local is the
// image's by local-exec, or another's by initial-exec. Null where `arena` is full.
static const uint8_t* tape_stream_access(const CTapeStreamUnit* unit, bool pic, Arena* arena)
{
    uint8_t* const access = (uint8_t*)arena_push_array(arena, (uint64_t)unit->symbol_count + 1u, 1, 1);
    for (uint32_t s = 0; access != NULL && s < unit->symbol_count; s += 1)
    {
        const uint32_t flags = unit->symbol_flags[s];
        const bool own = (flags & (BUSTER_C_TAPE_SYMBOL_INTERNAL | BUSTER_C_TAPE_SYMBOL_DEFINED)) != 0;
        const bool preemptible = (flags & (BUSTER_C_TAPE_SYMBOL_INTERNAL | BUSTER_C_TAPE_SYMBOL_HIDDEN | BUSTER_C_TAPE_SYMBOL_PROTECTED)) == 0;
        const bool reached = own && !(pic && preemptible);
        access[s] = (flags & BUSTER_C_TAPE_SYMBOL_THREAD_LOCAL) != 0 ? (reached && !pic ? BUSTER_TIER0_ACCESS_LOCAL_EXEC : BUSTER_TIER0_ACCESS_INITIAL_EXEC) :
                    reached || s == 0                                 ? BUSTER_TIER0_ACCESS_DIRECT : BUSTER_TIER0_ACCESS_GOT;
    }
    return access;
}

// The hand-over's function as a Tier0Function over the same columns, with the ABI rows its scalar classes give. False
// where `arena` is full.
static bool tape_stream_function(const CTapeStreamUnit* unit, const uint8_t* access, const TapeStreamOptions* options, const CTapeStreamFunction* source, Tier0Function* function, Arena* arena)
{
    AbiLocation* const parameters = (AbiLocation*)arena_push_array(arena, (uint64_t)source->parameter_count + 1u, sizeof(AbiLocation), _Alignof(AbiLocation));
    AbiCall* const calls = (AbiCall*)arena_push_array(arena, (uint64_t)source->call_count + 1u, sizeof(AbiCall), _Alignof(AbiCall));
    AbiLocation* const arguments = (AbiLocation*)arena_push_array(arena, (uint64_t)source->argument_count + 1u, sizeof(AbiLocation), _Alignof(AbiLocation));
    const bool ok = parameters != NULL && calls != NULL && arguments != NULL;
    if (ok)
    {
        uint32_t integers = 0;
        uint32_t stack = 0;
        for (uint32_t p = 0; p < source->parameter_count; p += 1)
        {
            parameters[p] = tape_stream_location(source->local_classes[p], &integers, &stack);
        }
        for (uint32_t c = 0; c < source->call_count; c += 1)
        {
            integers = 0;
            stack = 0;
            for (uint32_t a = 0; a < source->call_argument_counts[c]; a += 1)
            {
                const uint32_t at = source->call_first[c] + a;
                arguments[at] = tape_stream_location(source->argument_classes[at], &integers, &stack);
            }
            calls[c] = (AbiCall){ .stack_bytes = stack, .stack_alignment_log2 = 4, .integer_registers = (uint8_t)integers, .result = tape_stream_return(source->call_result_classes[c]) };
        }
        *function = (Tier0Function){
            .kinds = source->kinds,
            .classes = source->classes,
            .values = source->values,
            .count = source->count,
            .local_classes = source->local_classes,
            .local_flags = source->local_flags,
            .local_count = source->local_count,
            .parameter_count = source->parameter_count,
            .parameters = parameters,
            .result = tape_stream_return(source->result_class),
            .call_targets = source->call_targets,
            .call_first = source->call_first,
            .call_argument_counts = source->call_argument_counts,
            .call_variadic = source->call_variadic,
            .calls = calls,
            .argument_locations = arguments,
            .argument_classes = source->argument_classes,
            .call_count = source->call_count,
            .argument_count = source->argument_count,
            .symbol_access = access,
            .symbol_count = unit->symbol_count,
            .avx = options->avx,
            .avx512f = options->avx512f,
        };
    }
    return ok;
}

// --fault's change of a taken function's stream (in a copy of its columns): by `fault`, an entry's value, its kind or
// its class. The comparison must then fail.
static bool tape_stream_fault(Tier0Function* function, uint32_t fault, Arena* arena)
{
    uint8_t* const kinds = (uint8_t*)arena_push_array(arena, (uint64_t)function->count + 1u, sizeof(uint8_t), _Alignof(uint8_t));
    uint8_t* const classes = (uint8_t*)arena_push_array(arena, (uint64_t)function->count + 1u, sizeof(uint8_t), _Alignof(uint8_t));
    uint64_t* const values = (uint64_t*)arena_push_array(arena, (uint64_t)function->count + 1u, sizeof(uint64_t), _Alignof(uint64_t));
    const bool ok = kinds != NULL && classes != NULL && values != NULL && function->count != 0;
    if (ok)
    {
        memcpy(kinds, function->kinds, function->count);
        memcpy(classes, function->classes, function->count);
        memcpy(values, function->values, (uint64_t)function->count * 8u);
        const uint32_t at = (fault / 3u) % function->count;
        switch (fault % 3u)
        {
            case 0: values[at] += 1u; break;
            case 1: kinds[at] = kinds[at] == BUSTER_TYPED_NEG ? BUSTER_TYPED_NOT : BUSTER_TYPED_NEG; break;
            default: classes[at] = classes[at] == BUSTER_TYPED_CLASS_I32 ? BUSTER_TYPED_CLASS_U32 : BUSTER_TYPED_CLASS_I32; break;
        }
        function->kinds = kinds;
        function->classes = classes;
        function->values = values;
    }
    return ok;
}

// A refusal's count by its reason (the sink's static strings, compared as text).
typedef struct TapeStreamReason TapeStreamReason;
struct TapeStreamReason
{
    const char* reason;
    uint32_t count;
};

#define BUSTER_TAPE_STREAM_REASONS 64u

static void tape_stream_count_reason(TapeStreamReason* reasons, uint32_t* count, const char* reason)
{
    uint32_t at = 0;
    while (at < *count && strcmp(reasons[at].reason, reason) != 0)
    {
        at += 1;
    }
    if (at < *count)
    {
        reasons[at].count += 1;
    }
    else if (*count < BUSTER_TAPE_STREAM_REASONS)
    {
        reasons[at] = (TapeStreamReason){ .reason = reason, .count = 1 };
        *count += 1;
    }
}

static int run_tape_stream_tests(int argc, char** argv)
{
    char** files = calloc((uint64_t)argc + 1, sizeof(char*));
    char** flags = calloc((uint64_t)argc + 1, sizeof(char*));
    char** command = calloc((uint64_t)argc + 8, sizeof(char*));
    uint32_t file_count = 0;
    uint32_t flag_count = 0;
    const char* print = NULL;
    bool lowered_only = false;
    bool list_refusals = false;
    bool fault_asked = false;
    uint64_t fault = 0;
    uint64_t expect_taken = 0;
    bool valid = files != NULL && flags != NULL && command != NULL;
    for (int i = 0; valid && i < argc; i += 1)
    {
        if (strcmp(argv[i], "--print") == 0)
        {
            valid = i + 1 < argc;
            print = valid ? argv[++i] : NULL;
        }
        else if (strcmp(argv[i], "--lowered") == 0)
        {
            lowered_only = true;
        }
        else if (strcmp(argv[i], "--refusals") == 0)
        {
            list_refusals = true;
        }
        else if (strcmp(argv[i], "--fault") == 0 || strcmp(argv[i], "--expect-taken") == 0)
        {
            const bool is_fault = argv[i][2] == 'f';
            char* end = NULL;
            valid = i + 1 < argc;
            const uint64_t number = valid ? strtoull(argv[++i], &end, 10) : 0;
            valid = valid && end != argv[i] && *end == 0;
            fault = is_fault ? number : fault;
            fault_asked |= is_fault;
            expect_taken = is_fault ? expect_taken : number;
        }
        else if (argv[i][0] != '-')
        {
            files[file_count++] = argv[i];
        }
        else
        {
            flags[flag_count++] = argv[i];
            if (pp_option_takes_value(argv[i]))
            {
                valid = i + 1 < argc;
                flags[flag_count++] = valid ? argv[++i] : NULL;
            }
        }
    }
    valid = valid && file_count != 0;
    int status = valid ? 0 : 2;
    uint64_t taken = 0;
    uint64_t equal = 0;
    uint64_t different = 0;
    uint64_t invalid = 0;
    uint64_t refused = 0;
    uint64_t unselected = 0;
    uint64_t lowering_only = 0;
    uint64_t units_left = 0;
    uint64_t faults_caught = 0;
    uint64_t faults_missed = 0;
    TapeStreamReason reasons[BUSTER_TAPE_STREAM_REASONS];
    uint32_t reason_count = 0;
    for (uint32_t u = 0; valid && u < file_count; u += 1)
    {
        Arena lowered = arena_reserve(UINT64_C(1) << 36);
        Arena tables = arena_reserve(UINT64_C(1) << 34);
        IrSourceFile prepared;
        ir_source_prepare(&prepared, files[u], flags, flag_count, &lowered, &tables, true, false);
        if (prepared.status != IR_SOURCE_PREPARED)
        {
            fprintf(stderr, "test-tape-stream: %s: %s\n", files[u], prepared.reason);
            status = 1;
        }
        const TapeStreamNames lowered_names = { .link = prepared.link };
        if (prepared.status == IR_SOURCE_PREPARED && lowered_only)
        {
            for (uint32_t f = 0; f < prepared.count; f += 1)
            {
                printf("%s: %s (lowered)\n", files[u], prepared.functions[f].name);
                tape_stream_print(stdout, prepared.functions[f].function, &lowered_names);
            }
        }
        else if (prepared.status == IR_SOURCE_PREPARED)
        {
            // The driver's own -c of the file, its tape request handed to the stream variant.
            CTapeStreamUnit unit = { 0 };
            uint32_t count = 0;
            command[count++] = "-c";
            command[count++] = "-o";
            command[count++] = "/dev/null";
            for (uint32_t i = 0; i < flag_count; i += 1)
            {
                command[count++] = flags[i];
            }
            command[count++] = files[u];
            static const CTapeStreamReader reader = { .lowered_call = tape_stream_lowered_call };
            check_driver_tape_streams = &unit;
            check_driver_tape_stream_reader = &reader;
            const int compiled = run_check_command((int)count, command, true);
            check_driver_tape_streams = NULL;
            check_driver_tape_stream_reader = NULL;
            if (compiled != 0)
            {
                fprintf(stderr, "test-tape-stream: %s: the driver's -c failed (%d)\n", files[u], compiled);
                status = 1;
            }
            else if (unit.memory == NULL)
            {
                units_left += 1;
            }
            const TapeStreamNames tape_names = { .unit = &unit };
            TapeStreamOptions options;
            const bool read = tape_stream_options(&options, files[u], flags, flag_count, &tables);
            const uint8_t* const access = unit.memory != NULL && read ? tape_stream_access(&unit, options.pic, &lowered) : NULL;
            uint8_t* const matched = prepared.count != 0 ? calloc(prepared.count, 1) : NULL;
            for (uint32_t f = 0; f < unit.function_count; f += 1)
            {
                const CTapeStreamFunction* const source = &unit.functions[f];
                uint32_t partner = UINT32_MAX;
                for (uint32_t l = 0; l < prepared.count && partner == UINT32_MAX; l += 1)
                {
                    if (prepared.functions[l].name_length == source->name_length && memcmp(prepared.functions[l].name, source->name, source->name_length) == 0)
                    {
                        partner = l;
                    }
                }
                if (partner != UINT32_MAX && matched != NULL)
                {
                    matched[partner] = 1;
                }
                if (source->refusal != NULL)
                {
                    refused += 1;
                    tape_stream_count_reason(reasons, &reason_count, source->refusal);
                    if (list_refusals)
                    {
                        printf("%s: %.*s: refused: %s\n", files[u], (int)source->name_length, (const char*)source->name, source->refusal);
                    }
                }
                else
                {
                    Tier0Function function;
                    const uint64_t mark = lowered.length;
                    const bool made = access != NULL && tape_stream_function(&unit, access, &options, source, &function, &lowered) && (!fault_asked || tape_stream_fault(&function, (uint32_t)(fault + taken), &lowered));
                    const Tier0Check check = made ? tier0_validate(&function) : (Tier0Check){ .error = TIER0_ERROR_MEMORY, .rule = "the test's arena is full" };
                    char* const tape_text = made ? tape_stream_text(&function, &tape_names) : NULL;
                    char* const lowered_text = partner != UINT32_MAX ? tape_stream_text(prepared.functions[partner].function, &lowered_names) : NULL;
                    const bool same = tape_text != NULL && lowered_text != NULL && strcmp(tape_text, lowered_text) == 0;
                    taken += 1;
                    if (print != NULL && source->name_length == strlen(print) && memcmp(source->name, print, source->name_length) == 0)
                    {
                        printf("%s: %s (tape)\n%s%s: %s (lowered)\n%s", files[u], print, tape_text != NULL ? tape_text : "", files[u], print, lowered_text != NULL ? lowered_text : "(not selected)\n");
                    }
                    if (fault_asked)
                    {
                        // The control: a changed stream must be found by the validator or by the comparison.
                        const bool caught = check.error != TIER0_OK || (partner != UINT32_MAX && !same);
                        faults_caught += caught && partner != UINT32_MAX;
                        faults_missed += !caught && partner != UINT32_MAX;
                    }
                    else if (check.error != TIER0_OK)
                    {
                        invalid += 1;
                        status = 1;
                        fprintf(stderr, "test-tape-stream: %s: %.*s: tier0_validate refuses the tape's stream at entry %u: %s\n", files[u], (int)source->name_length,
                                (const char*)source->name, check.node, check.rule != NULL ? check.rule : "?");
                    }
                    else if (partner == UINT32_MAX)
                    {
                        unselected += 1;
                        if (list_refusals)
                        {
                            printf("%s: %.*s: taken, and the lowering didn't select it\n", files[u], (int)source->name_length, (const char*)source->name);
                        }
                    }
                    else if (same)
                    {
                        equal += 1;
                    }
                    else
                    {
                        different += 1;
                        status = 1;
                        fprintf(stderr, "test-tape-stream: %s: %.*s: the tape's stream differs from the lowering's\n--- tape\n%s--- lowered\n%s", files[u], (int)source->name_length,
                                (const char*)source->name, tape_text != NULL ? tape_text : "", lowered_text != NULL ? lowered_text : "");
                    }
                    free(lowered_text);
                    free(tape_text);
                    arena_pop_to(&lowered, mark);
                }
            }
            for (uint32_t l = 0; l < prepared.count; l += 1)
            {
                const bool alone = matched == NULL || matched[l] == 0;
                lowering_only += alone;
                if (alone && list_refusals)
                {
                    printf("%s: %s: the lowering's alone%s\n", files[u], prepared.functions[l].name, unit.memory == NULL ? " (the unit left the tape path)" : "");
                }
            }
            free(matched);
            c_tape_stream_release(&unit);
        }
        arena_release(&tables);
        arena_release(&lowered);
    }
    if (valid && !lowered_only)
    {
        printf("test-tape-stream: %u files: %" PRIu64 " functions taken (%" PRIu64 " equal to the lowering's, %" PRIu64 " different, %" PRIu64 " invalid, %" PRIu64
               " the lowering didn't select), %" PRIu64 " refused, %" PRIu64 " of the lowering's without a tape function, %" PRIu64 " units left the tape path\n",
               file_count, taken, equal, different, invalid, unselected, refused, lowering_only, units_left);
        for (uint32_t r = 0; r < reason_count; r += 1)
        {
            printf("  refused %u: %s\n", reasons[r].count, reasons[r].reason);
        }
        if (fault_asked)
        {
            printf("test-tape-stream: --fault %" PRIu64 ": %" PRIu64 " changed streams found, %" PRIu64 " missed\n", fault, faults_caught, faults_missed);
            status = faults_caught != 0 && faults_missed == 0 ? status : 1;
        }
        if (equal < expect_taken && !fault_asked)
        {
            fprintf(stderr, "test-tape-stream: %" PRIu64 " functions equal to the lowering's, fewer than the %" PRIu64 " expected\n", equal, expect_taken);
            status = 1;
        }
    }
    if (!valid)
    {
        fprintf(stderr, "usage: compiler test-tape-stream [--print NAME] [--lowered] [--refusals] [--fault N] [--expect-taken N] [options] file...\n");
    }
    free(command);
    free(flags);
    free(files);
    return status;
}
