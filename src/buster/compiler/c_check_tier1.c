// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// The C driver's --tier1 (#138's piece for #140): a body's typed stream compiled by Tier 1's pipeline rather than by
// Tier 0: lowered to the shared IR (ir_lower.c), promoted to SSA (ssa_ir.c), optimized (ir_optimize.c's SCCP, dead
// code and CFG cleanup), selected (tier1_select.c) using the optimizer's retained final verification analyses
// (ir_optimize_verified.c, #1055), and emitted (tier1_emit.c, whose CFG consumer allocates a general CFG's values
// over it, tier1_cfg.c), each step with --scalar by its scalar twin. The emission's check_program_emit_tier1 calls
// it for each body and gives Tier 0 only explicit unsupported bodies, so that a program of both tiers' functions is
// one System V program. Tier 1's code is the emission's tier-neutral result (EmittedCode, #1056) with its frame
// emitter's own frame events (check_tier1_frame), which the emission resolves into its unwind table as it does Tier
// 0's; and with -g, its source events at the function's granularity (the body's start and the epilogue:
// docs/tier1.md's "Debug information"). Include after tier1_emit.c and c_check_program_emit.c.

#include "ir_optimize_verified.c"
#include "ir_wide.c"
#include "ir_vector_split.c"
#include "ir_truth.c"
#include "ir_if_convert.c"
#include "ir_thread.c"
#include "ir_switch_table.c"
#include "ir_vectorize_loops.c"
#include "ir_vectorize_target.c"
#include "ir_store_motion.c"
#include "tier1_schedule_ir.c"
#include "c_check_tier1_schedule.c"

_Static_assert(BUSTER_TIER1_ACCESS_DIRECT == BUSTER_TIER0_ACCESS_DIRECT && BUSTER_TIER1_ACCESS_GOT == BUSTER_TIER0_ACCESS_GOT && BUSTER_TIER1_ACCESS_LOCAL_EXEC == BUSTER_TIER0_ACCESS_LOCAL_EXEC &&
                   BUSTER_TIER1_ACCESS_INITIAL_EXEC == BUSTER_TIER0_ACCESS_INITIAL_EXEC,
               "Tier 1 reads Tier 0's access column");
_Static_assert(BUSTER_TIER1_EMIT_LITERAL == BUSTER_EMITTED_LITERAL, "Tier 1's literals' targets are the emitted code's (#2744)");

// #3641's runtime vector construction uses the existing EVEX lane inserts, splats and width changes. Preserve the
// memory construction at narrower output targets, where those operations would introduce a selection refusal.
static bool check_tier1_vector_construction(uint64_t features)
{
    const uint64_t required = BUSTER_X86_FEATURE(AVX512F) | BUSTER_X86_FEATURE(AVX512BW) | BUSTER_X86_FEATURE(AVX512DQ) | BUSTER_X86_FEATURE(AVX512VL);
    return (features & required) == required;
}

// The emitter's nested cause domains, indexed by Tier1EmitCause. The public emitter error wraps these; the outcome
// keeps the nested cause and error too, and the full table is regression-tested below (test-check-lanes).
static const CheckTier1Cause check_tier1_emission_causes[] = {
    CHECK_TIER1_CAUSE_EMISSION,
    CHECK_TIER1_CAUSE_IR,
    CHECK_TIER1_CAUSE_LIVENESS,
    CHECK_TIER1_CAUSE_ALLOCATION,
    CHECK_TIER1_CAUSE_CFG_ALLOCATION,
    CHECK_TIER1_CAUSE_FRAME,
    CHECK_TIER1_CAUSE_CERTIFICATE,
};
_Static_assert(BUSTER_ARRAY_LENGTH(check_tier1_emission_causes) == TIER1_EMIT_CAUSE_CERTIFICATE + 1, "every Tier1EmitCause has a CheckTier1Cause");

// The test control's raw emitter handoff, from the outcome's cause domain. A forced nested failure uses the same
// outcome classification and wrapper path as a real Tier1EmitDiagnostic.
static Tier1EmitCause check_tier1_fault_emission_cause(CheckTier1Cause cause)
{
    switch (cause)
    {
        case CHECK_TIER1_CAUSE_IR: return TIER1_EMIT_CAUSE_IR;
        case CHECK_TIER1_CAUSE_LIVENESS: return TIER1_EMIT_CAUSE_LIVENESS;
        case CHECK_TIER1_CAUSE_ALLOCATION: return TIER1_EMIT_CAUSE_ALLOCATION;
        case CHECK_TIER1_CAUSE_CFG_ALLOCATION: return TIER1_EMIT_CAUSE_CFG_ALLOCATION;
        case CHECK_TIER1_CAUSE_FRAME: return TIER1_EMIT_CAUSE_FRAME;
        case CHECK_TIER1_CAUSE_CERTIFICATE: return TIER1_EMIT_CAUSE_CERTIFICATE;
        default: return TIER1_EMIT_CAUSE_NONE;
    }
}

static CheckTier1Outcome check_tier1_failure(CheckTier1Stage stage, CheckTier1Cause cause, uint32_t error, uint32_t instruction, uint32_t detail)
{
    CheckTier1Category category = CHECK_TIER1_INTERNAL;
    switch (cause)
    {
        case CHECK_TIER1_CAUSE_ADMISSION:
            category = error == BUSTER_CHECK_TIER1_NAKED || error == BUSTER_CHECK_TIER1_RETURNS_TWICE || error == BUSTER_CHECK_TIER1_GUARDED ||
                               error == BUSTER_CHECK_TIER1_TRACKED || error == BUSTER_CHECK_TIER1_EH_PADS ? CHECK_TIER1_UNSUPPORTED : category;
            break;
        case CHECK_TIER1_CAUSE_IR:
            category = error == IR_ERROR_UNSUPPORTED ? CHECK_TIER1_UNSUPPORTED : error == IR_ERROR_MEMORY || error == IR_ERROR_LIMIT ? CHECK_TIER1_RESOURCE_FAILURE : category;
            break;
        case CHECK_TIER1_CAUSE_DOMINATORS:
            category = error == DOMINATOR_NO_MEMORY || error == DOMINATOR_MATRIX_LIMIT ? CHECK_TIER1_RESOURCE_FAILURE : category;
            break;
        case CHECK_TIER1_CAUSE_SELECTION:
            category = error == TIER1_SELECT_ERROR_UNSUPPORTED || error == TIER1_SELECT_ERROR_TARGET ? CHECK_TIER1_UNSUPPORTED :
                       error == TIER1_SELECT_ERROR_MEMORY || error == TIER1_SELECT_ERROR_LIMIT ? CHECK_TIER1_RESOURCE_FAILURE : category;
            break;
        case CHECK_TIER1_CAUSE_EMISSION:
            category = error == TIER1_EMIT_UNSUPPORTED || error == TIER1_EMIT_TARGET ? CHECK_TIER1_UNSUPPORTED :
                       error == TIER1_EMIT_MEMORY || error == TIER1_EMIT_LIMIT ? CHECK_TIER1_RESOURCE_FAILURE : category;
            break;
        case CHECK_TIER1_CAUSE_ARENA:
            category = error == BUSTER_CHECK_TIER1_ARENA_RESERVE || error == BUSTER_CHECK_TIER1_ARENA_OUTPUT || error == BUSTER_CHECK_TIER1_ARENA_SCHEDULE ?
                           CHECK_TIER1_RESOURCE_FAILURE : category;
            break;
        case CHECK_TIER1_CAUSE_LIVENESS:
            category = error == TIER1_LIVENESS_UNSUPPORTED ? CHECK_TIER1_UNSUPPORTED :
                       error == TIER1_LIVENESS_MEMORY || error == TIER1_LIVENESS_LIMIT ? CHECK_TIER1_RESOURCE_FAILURE : category;
            break;
        case CHECK_TIER1_CAUSE_ALLOCATION:
            category = error == TIER1_ALLOCATION_CAPACITY ? CHECK_TIER1_RESOURCE_FAILURE : category;
            break;
        case CHECK_TIER1_CAUSE_CFG_ALLOCATION:
            category = error == TIER1_CFG_CAPACITY ? CHECK_TIER1_RESOURCE_FAILURE : category;
            break;
        case CHECK_TIER1_CAUSE_FRAME:
            category = error == TIER1_FRAME_CAPACITY || error == TIER1_FRAME_OVERFLOW ? CHECK_TIER1_RESOURCE_FAILURE : category;
            break;
        case CHECK_TIER1_CAUSE_CERTIFICATE:
            // A refused certificate is an allocation the allocator got wrong, or code the emitter got wrong (its
            // Tier1CertEmittedReason plus BUSTER_TIER1_EMIT_CODE_CERTIFICATE, #939): internal, never Tier 0's to hide. Either
            // checker's capacity is a resource failure.
            category = error == TIER1_CERT_CAPACITY || error == (BUSTER_TIER1_EMIT_CODE_CERTIFICATE | TIER1_CERT_EMITTED_CAPACITY) ? CHECK_TIER1_RESOURCE_FAILURE : category;
            break;
        default:
            break;
    }
    const CheckTier1Outcome outcome = {
        .stage = stage,
        .category = category,
        .cause = cause,
        .error = error,
        .instruction = instruction,
        .detail = detail,
        .operation = IR_OP_COUNT,
    };
    return check_tier1_policy(outcome, false);
}

static CheckTier1Outcome check_tier1_step(CheckTier1Stage stage, CheckTier1Cause cause, uint32_t error, uint32_t instruction, uint32_t detail, const CheckTier1Fault* fault)
{
    if (error == 0 && fault != NULL && fault->stage == stage)
    {
        cause = fault->cause;
        error = fault->error;
        instruction = fault->instruction;
        detail = fault->detail;
    }
    const CheckTier1Outcome success = { .category = CHECK_TIER1_SUCCESS, .instruction = BUSTER_IR_NONE, .operation = IR_OP_COUNT };
    return error == 0 ? success : check_tier1_failure(stage, cause, error, instruction, detail);
}

// The kinds of the call at `node` (CheckTier1CallKind's bits), for a selection refusal there (#1116): each shape of it
// that the selector's call boundary doesn't take, by the selector's own predicates (tier1_select_call_supported's), so
// that the report follows the boundary as it grows; and whether it is indirect or variadic, which the boundary takes.
// An ABI record the boundary refuses, the call's or an argument's, is `abi-record`; an argument without one is named by
// its type. Staging past the red zone is frame storage (#1450), not a selection refusal. Every argument is looked at,
// those past the boundary's limit too (the verifier bounds them all), so that a call past the limit still names its
// other kinds.
static uint32_t check_tier1_call_kinds(const IrFunction* ir, uint32_t node)
{
    const bool call = node < ir->instruction_count && (ir->op[node] == IR_CALL || ir->op[node] == IR_CALL_INDIRECT) && ir->b[node] < ir->call_count;
    uint32_t kinds = 0;
    if (call)
    {
        const IrCall* descriptor = &ir->calls[ir->b[node]];
        const uint32_t result = ir->type[node];
        kinds |= (ir->op[node] == IR_CALL_INDIRECT ? 1u : 0) << CHECK_TIER1_CALL_INDIRECT;
        kinds |= (descriptor->variadic ? 1u : 0) << CHECK_TIER1_CALL_VARIADIC;
        kinds |= (tier1_select_call_abi(ir, node, descriptor) ? 0 : 1u) << CHECK_TIER1_CALL_ABI_RECORD;
        kinds |= (descriptor->argument_count > BUSTER_TIER1_SELECT_MAX_ARGUMENTS ? 1u : 0) << CHECK_TIER1_CALL_STACK_ARGUMENTS;
        kinds |= (tier1_select_call_arity(descriptor) ? 0 : 1u) << CHECK_TIER1_CALL_ARGUMENT_COUNT;
        for (uint32_t argument = 0; argument < descriptor->argument_count; argument += 1)
        {
            const uint32_t type = tier1_select_argument_type(ir, descriptor, argument);
            const IrPassed* record = tier1_select_argument_record(ir, descriptor, argument);
            const bool taken = record != 0 ? tier1_select_record_supported(record, type) : tier1_select_call_argument(type);
            const uint32_t shape = record != 0 ? CHECK_TIER1_CALL_ABI_RECORD : type == IR_I1 || type == IR_I8 || type == IR_I16 ? CHECK_TIER1_CALL_NARROW_ARGUMENT : CHECK_TIER1_CALL_OTHER_ARGUMENT;
            kinds |= (taken ? 0 : 1u) << shape;
        }
        kinds |= (tier1_select_call_result(result) ? 0 : 1u) << CHECK_TIER1_CALL_OTHER_RESULT;
    }
    return kinds;
}

static uint32_t check_tier1_operation(CheckTier1Outcome outcome)
{
    // This is only the legacy bounded histogram. The outcome itself never truncates an error or a location.
    return outcome.cause != CHECK_TIER1_CAUSE_SELECTION ? BUSTER_CHECK_TIER1_OPERATIONS :
           outcome.error == TIER1_SELECT_ERROR_UNSUPPORTED ? outcome.operation :
           outcome.error < BUSTER_CHECK_TIER1_OPERATIONS - IR_OP_COUNT ? IR_OP_COUNT + outcome.error : BUSTER_CHECK_TIER1_OPERATIONS;
}

static void check_tier1_lane_release(CheckTier1Lane* lane)
{
    for (uint32_t k = 0; k < BUSTER_CHECK_TIER1_STEPS; k += 1)
    {
        arena_release(&lane->steps[k]);
    }
    arena_release(&lane->scratch);
    arena_release(&lane->forms);
    arena_release(&lane->inline_arena);
    check_tier1_counter_close(&lane->working.counter);
    *lane = (CheckTier1Lane){ 0 };
}

_Static_assert(BUSTER_CHECK_TIER1_VECTORIZE_COUNTS == 7 + IR_VECTORIZE_REFUSALS, "the report keeps every vectorizer count");
_Static_assert(TIER1_SWEEP_REFUSALS < BUSTER_CHECK_TIER1_SWEEP_OUTCOMES, "the report keeps every sweep outcome and the sweeps' errors");
_Static_assert(BUSTER_CHECK_TIER1_STORE_MOTION_COUNTS == IR_STORE_MOTION_OUTCOME_COUNT + IR_STORE_MOTION_KEY_COUNT + 3 + IR_STORE_MOTION_SINK_COUNT + 1, "the report keeps every store motion count");
_Static_assert(BUSTER_CHECK_TIER1_PASS_SCCP == BUSTER_IR_OPTIMIZE_SCCP && BUSTER_CHECK_TIER1_PASS_DCE == BUSTER_IR_OPTIMIZE_DCE &&
                   BUSTER_CHECK_TIER1_PASS_CFG == BUSTER_IR_OPTIMIZE_CFG && BUSTER_CHECK_TIER1_PASS_MERGE == BUSTER_IR_OPTIMIZE_MERGE,
               "--tier1-passes= passes the optimizer's own bits");

// The passes `lane`'s bodies run (BUSTER_CHECK_TIER1_PASS_*): the default pipeline's, turned over where --tier1-passes=
// turned them (CheckTier1Lane.passes, #139).
static uint32_t check_tier1_passes_on(const CheckTier1Lane* lane)
{
    return (BUSTER_CHECK_TIER1_PASSES_DEFAULT ^ lane->passes) & BUSTER_CHECK_TIER1_PASSES_ALL;
}

// Reserve the lane's required arenas and the passes requested by `optional` (bit k for step
// BUSTER_CHECK_TIER1_STEPS_ALWAYS + k). A body can reserve more on demand. Empty them all between bodies.
static bool check_tier1_lane_prepare(CheckTier1Lane* lane, uint8_t optional)
{
    if (!lane->reserved || (lane->optional_reserved & optional) != optional)
    {
        for (uint32_t k = 0; k < BUSTER_CHECK_TIER1_STEPS; k += 1)
        {
            arena_release(&lane->steps[k]);
        }
        arena_release(&lane->scratch);
        arena_release(&lane->forms);
        for (uint32_t k = 0; k < BUSTER_CHECK_TIER1_STEPS; k += 1)
        {
            const bool reserve = k < BUSTER_CHECK_TIER1_STEPS_ALWAYS || ((optional >> (k - BUSTER_CHECK_TIER1_STEPS_ALWAYS)) & 1) != 0;
            lane->steps[k] = reserve ? arena_reserve(UINT64_C(1) << 34) : (Arena){ 0 };
        }
        lane->scratch = arena_reserve(UINT64_C(1) << 36);
        const uint64_t forms = X86_FORM_COUNT + sizeof(IrVectorizeTarget) + 64;
        lane->forms = arena_reserve_small(forms, forms);
        lane->allowed = BUSTER_ARENA_PUSH_ARRAY(&lane->forms, uint8_t, X86_FORM_COUNT);
        lane->vectorize = BUSTER_ARENA_PUSH_ARRAY(&lane->forms, IrVectorizeTarget, 1);
        lane->reserved = true;
        lane->optional_reserved = optional;
        // The new forms arena is empty: the target's forms must be built again even for the same target.
        lane->targeted = false;
    }
    bool valid = lane->scratch.base != 0 && lane->allowed != 0 && lane->vectorize != 0;
    for (uint32_t k = 0; k < BUSTER_CHECK_TIER1_STEPS; k += 1)
    {
        const bool reserved = k < BUSTER_CHECK_TIER1_STEPS_ALWAYS || ((optional >> (k - BUSTER_CHECK_TIER1_STEPS_ALWAYS)) & 1) != 0;
        valid = valid && (!reserved || lane->steps[k].base != 0);
        arena_pop_to(&lane->steps[k], 0);
    }
    arena_pop_to(&lane->scratch, 0);
    return valid;
}

// A lane can build a callee's inline summary while compiling a caller with different target attributes.
// Refresh the shared forms for the current function before vectorizing or selecting its instructions.
static void check_tier1_lane_target(CheckTier1Lane* lane, const X86Target* target)
{
    const bool same = lane->targeted && lane->target.features == target->features && lane->target.extensions == target->extensions &&
                      lane->target.architecture == target->architecture && lane->target.native_znver5 == target->native_znver5;
    if (!same)
    {
        x86_target_forms(target, lane->allowed);
        ir_vectorize_target_tier1(lane->allowed, lane->vectorize);
        lane->target = *target;
        lane->targeted = true;
    }
}

// Optional step BUSTER_CHECK_TIER1_STEPS_ALWAYS + k's arena, reserved where a body first needs it: #2781's passes run
// only in a function that has vector or mask values, which the lane's options don't say. Returns false if it can't be
// reserved.
static bool check_tier1_lane_reserve(CheckTier1Lane* lane, uint32_t k)
{
    Arena* arena = &lane->steps[BUSTER_CHECK_TIER1_STEPS_ALWAYS + k];
    if (arena->base == 0)
    {
        *arena = arena_reserve(UINT64_C(1) << 34);
        lane->optional_reserved |= arena->base != 0 ? (uint8_t)(1u << k) : 0;
    }
    return arena->base != 0;
}

// Tier 1's code's frame as the emission takes it (#1056): its frame emitter's own events (tier1_frame_emit, at the
// records it wrote: the prologue's, then each return's epilogue's, bracketed by the body's rules remembered and restored
// after its ret), checked against the exits it records: each a ret in the code, each bracket's restoring right after
// one, in order. A frame whose last record is its last return's ret is closed: the emission drops that epilogue's
// bracket (unwind_rows_canonical), so that its CFI is the fixed frame's where the frame is one. Also -g's source events
// (EmittedCode's): the body's start, generated code at the declaration's line, and the closing brace's row from the
// last epilogue's first record where the frame is closed. Tier 1's IR keeps no source positions yet: its rows are the
// function's alone. Returns false for a frame whose events aren't its exits': an internal publication failure, never an
// unsupported-input fallback.
static bool check_tier1_frame(const Tier1EmitResult* emitted, uint32_t count, uint32_t* epilogue)
{
    const X86Instruction* records = emitted->code.records;
    const uint32_t return_pop_slots = emitted->prepared.function != 0 ? emitted->prepared.function->result_abi.callee_pop_slots : 0;
    const uint32_t return_form = return_pop_slots != 0 ? X86_FORM_RET_IMM16 : X86_FORM_RET;
    bool valid = emitted->frame_event_count == 0 || emitted->frame_events != 0;
    for (uint32_t k = 0; valid && k < emitted->exit_count; k += 1)
    {
        const uint32_t exit = emitted->exits[k];
        valid = exit < count && records[exit].form == return_form && (k == 0 || exit > emitted->exits[k - 1]) &&
                (return_pop_slots == 0 || records[exit].immediate == (int32_t)(return_pop_slots * BUSTER_ABI_SLOT_BYTES));
    }
    // Each bracket closes right after an exit's ret, in the exits' order: the epilogue its remembering opens.
    uint32_t exit = 0;
    uint32_t opened = UINT32_MAX;
    *epilogue = emitted->exit_count != 0 ? emitted->exits[emitted->exit_count - 1] : count;
    for (uint32_t i = 0; valid && i < emitted->frame_event_count; i += 1)
    {
        const EmissionFrameEvent event = emitted->frame_events[i];
        if (event.kind == EMISSION_FRAME_REMEMBER_STATE)
        {
            valid = opened == UINT32_MAX;
            opened = event.at.boundary;
        }
        else if (event.kind == EMISSION_FRAME_RESTORE_STATE)
        {
            while (exit < emitted->exit_count && emitted->exits[exit] + 1 < event.at.boundary)
            {
                exit += 1;
            }
            valid = opened != UINT32_MAX && exit < emitted->exit_count && emitted->exits[exit] + 1 == event.at.boundary;
            *epilogue = valid && exit + 1 == emitted->exit_count ? opened : *epilogue;
            opened = UINT32_MAX;
        }
    }
    valid = valid && opened == UINT32_MAX;
    // Open: the code doesn't end in its last return's ret, so no epilogue row.
    const bool closed = count != 0 && emitted->exit_count != 0 && emitted->exits[emitted->exit_count - 1] == count - 1;
    *epilogue = closed ? *epilogue : count;
    return valid;
}

#include "c_check_tier1_debug.c"

// Body `b`'s jump tables (#3298), as ir_switch_tables takes them, in `scratch`: the lowering's tables of `function`
// (CheckLowerTable, sorted by function, which a binary search finds), each with the symbol its dispatch's GLOBAL_ADDRESS
// entry names in the typed stream, which the IR's symbol_addr keeps. `*first` is the first one's index in the
// lowering's tables. None where there is no lowering or `function` isn't body `b`'s.
static IrSwitchTable* check_tier1_switch_tables(const CheckProgramLowered* lowered, uint32_t b, const Tier0Function* function, Arena* scratch, uint32_t* count, uint32_t* first)
{
    const bool body = lowered != NULL && function->table_count != 0 && lowered->tables != NULL && function == lowered->functions + b;
    const uint32_t total = body ? lowered->table_count : 0;
    uint32_t low = 0;
    uint32_t high = total;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        const bool before = lowered->tables[middle].function < b;
        low = before ? middle + 1 : low;
        high = before ? high : middle;
    }
    uint32_t end = low;
    while (end < total && lowered->tables[end].function == b)
    {
        end += 1;
    }
    IrSwitchTable* tables = end > low ? BUSTER_ARENA_PUSH_ARRAY(scratch, IrSwitchTable, end - low) : NULL;
    for (uint32_t t = low; tables != NULL && t < end; t += 1)
    {
        const CheckLowerTable* table = lowered->tables + t;
        const bool addressed = table->address < function->count;
        tables[t - low] = (IrSwitchTable){
            .entries = table->entries,
            .count = table->count,
            .first = table->first_label,
            .symbol = addressed ? (uint32_t)function->values[table->address] : BUSTER_IR_NONE,
        };
    }
    *count = tables != NULL ? end - low : 0;
    *first = low;
    return tables;
}

// A function's IR as Tier 1's passes take it, after its lowering, its calls' expansion (#2541) and #866's solver: its
// verified-ness, which promotion then doesn't check again, and the unexpanded lowering, which promotion takes where it
// refuses the expansion or finds it past its limits (null where nothing was expanded).
typedef struct CheckTier1PassesInput CheckTier1PassesInput;
struct CheckTier1PassesInput
{
    const IrFunction* function;
    bool verified;
    const IrFunction* unexpanded;
    // Whether #866's solver took it whole (--tier1-gvn): #2781's, on vector and mask values alone, then doesn't run.
    bool numbered;
    // A candidate's summary (c_check_tier1_inline.c), which callers expand and then run these passes on again: the
    // unroller skips it, so that an expanded loop is unrolled once, in its caller, and the summary's size (which the
    // callers' expansion decisions read) is the loop's own.
    bool summary;
    // An original or inlined C body with a potentially volatile indirect access (#2805).
    bool vectorize_volatile;
    // The body's jump tables (#3298, check_tier1_switch_tables), which a switch of constants' dispatch may load. A
    // summary converts them too: no caller expands a body with labels, so a summary of one is its own code alone.
    const IrSwitchTable* tables;
    uint32_t table_count;
};

// What Tier 1's passes made of a function (check_tier1_passes): the optimized function and its verified analysis,
// --tier1-schedule=pre's counts, and whether promotion took the unexpanded lowering instead of the expansion.
typedef struct CheckTier1Passes CheckTier1Passes;
struct CheckTier1Passes
{
    IrOptimizeResult optimized;
    IrVerifiedAnalysis analysis;
    uint32_t pre_blocks;
    uint32_t pre_moved;
    // The operand sink's expressions (#2592).
    uint32_t sunk;
    // --tier1-passes=+licm's moved values (#139), or #2781's: the vector and mask values and the operands moved with them.
    uint32_t licm_moved;
    // The instructions #2781's solver's output has fewer than its input: the merged vector and mask values and what
    // was dead.
    uint32_t gvn_removed;
    // --tier1-passes=+vectorize's counts (#2743, BUSTER_CHECK_TIER1_VECTORIZE_COUNTS).
    uint32_t vectorize[BUSTER_CHECK_TIER1_VECTORIZE_COUNTS];
    // --tier1-passes=+unroll's loops (#2755).
    uint16_t unroll_outcomes[BUSTER_CHECK_TIER1_UNROLL_OUTCOMES];
    uint32_t unroll_copies;
    uint32_t unroll_reductions;
    uint32_t unroll_added;
    // Loop store motion's counts (#3309, BUSTER_CHECK_TIER1_STORE_MOTION_COUNTS).
    uint32_t store_motion[BUSTER_CHECK_TIER1_STORE_MOTION_COUNTS];
    // #3298's switches of constants: per input table (CheckTier1PassesInput.tables), its entries' values where its
    // dispatch became a load of them, which the emission writes in place of its labels' offsets; null where none did.
    int32_t** table_values;
    uint32_t tables_converted;
    bool unexpanded;
};

_Static_assert(BUSTER_CHECK_TIER1_UNROLL_OUTCOMES == IR_UNROLL_OUTCOME_COUNT, "a report counter for each of the unroller's outcomes");

// Whether `after` still has the columns and counts of `before` that its CFG reads: its blocks' bounds, its operations and
// operands (the terminators') and the lists a switch or an indirect branch names, so that a pass that left the function
// as it was (borrowed it) keeps the graph promotion's verification built for it (#1379). A pass that edits these columns
// in place retires the graph itself.
static bool check_tier1_graph_kept(const IrFunction* before, const IrFunction* after)
{
    return before->block_offsets == after->block_offsets && before->op == after->op && before->a == after->a && before->b == after->b && before->c == after->c &&
           before->extra == after->extra && before->labels == after->labels && before->instruction_count == after->instruction_count &&
           before->block_count == after->block_count && before->extra_count == after->extra_count && before->label_count == after->label_count;
}

// --verify's audit of the graph the next pass borrows (#1379): one that isn't the function's CFG as ir_cfg_validated
// builds it now, stale or written by an earlier borrower, fails the function as an internal error.
static CheckTier1Outcome check_tier1_audit_graph(const IrFunction* function, const IrCfg* graph, bool certify, Arena* scratch)
{
    const bool current = graph == NULL || !certify || ir_cfg_current(function, graph, scratch);
    return check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, current ? IR_OK : IR_ERROR_METADATA, BUSTER_IR_NONE, 0, NULL);
}

// The pipeline's last steps on `function`, whose columns the lane owns: #2592's operand sink, in place, and the optimizer
// (SCCP, dead-code removal, CFG cleanup and its merges as --tier1-passes= leaves them), whose function goes to `output`
// and its verified analysis to `analyses` under `revision`. check_tier1_passes ends with them, and so does a candidate's
// own code that unrolling or COPY pairing changed after its summary (check_tier1_finish_own).
// `graph`: the function's CFG (check_tier1_passes'), which the optimizer borrows where it takes the function as it is, or
// null.
static CheckTier1Outcome check_tier1_sink_optimize(CheckTier1Lane* lane, IrFunction* function, const IrCfg* graph, bool certify, const CheckTier1Fault* fault, Arena* output, Arena* analyses,
                                                   IrVerifiedRevision* revision, CheckTier1Passes* passes)
{
    Arena* scratch = &lane->scratch;
    const uint32_t on = check_tier1_passes_on(lane);
    CheckTier1Outcome outcome = check_tier1_step(CHECK_TIER1_COMPILED, CHECK_TIER1_CAUSE_IR, 0, BUSTER_IR_NONE, 0, NULL);
    CheckTier1Stage stage = outcome.stage;
    // #2592's operand sink: an expression of one value moves past that value's last reader in its segment, where its
    // result can take the value's register. With --verify, its order is checked as the preallocation schedule's is.
    if (stage == CHECK_TIER1_COMPILED)
    {
        const uint64_t mark = scratch->length;
        Tier1ScheduleIrOriginal original = { 0 };
        uint32_t* order = certify ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)function->instruction_count + 1) : 0;
        uint32_t* place = certify ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)function->instruction_count + 1) : 0;
        const bool copied = !certify || (order != 0 && place != 0 && tier1_schedule_ir_copy(function, scratch, &original));
        Tier1SinkIrStats sink_stats = { 0 };
        IrError error = copied ? tier1_schedule_ir_sink(function, scratch, order, &sink_stats) : IR_ERROR_MEMORY;
        error = error == IR_OK && certify && sink_stats.trees != 0 && !tier1_schedule_ir_verify(&original, function, order, place) ? IR_ERROR_STRUCTURE : error;
        arena_pop_to(scratch, mark);
        outcome = check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, error, BUSTER_IR_NONE, 0, NULL);
        stage = outcome.stage;
        passes->sunk = sink_stats.trees;
    }
    if (stage == CHECK_TIER1_COMPILED)
    {
        // SCCP, dead-code removal, CFG cleanup and its merges and value numbering with memory (#2718) as --tier1-passes=
        // leaves them; the rewrite and its verification run whatever they are.
        IrOptimizeOptions options = ir_optimize_options();
        options.passes = (on & (BUSTER_IR_OPTIMIZE_SCCP | BUSTER_IR_OPTIMIZE_DCE | BUSTER_IR_OPTIMIZE_CFG | BUSTER_IR_OPTIMIZE_MERGE)) | BUSTER_IR_OPTIMIZE_LAYOUT |
                        BUSTER_IR_OPTIMIZE_IDENTITY | ((on & BUSTER_CHECK_TIER1_PASS_MEMORY) != 0 ? BUSTER_IR_OPTIMIZE_MEMORY : 0);
        // #1379: a release compile's optimizer takes its input as the passes since promotion left it, unchecked: its own
        // result's full check before selection is the load-bearing one. With --verify, as in the pipeline's tests, it
        // checks its input first (shape, rows, CFG, joins and dominance), so that each pass's output is verified.
        const bool validated = !certify;
        const IrCheck check = ir_optimize_verified_path(function, output, analyses, scratch, options, revision, &passes->optimized, &passes->analysis, validated,
                                                       validated && passes->sunk == 0 ? graph : NULL);
        outcome = check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, check.error, check.instruction, check.detail, fault);
        outcome.dominance_checked = check.dominance_checked;
        outcome.operation = check.instruction < function->instruction_count ? function->op[check.instruction] : IR_OP_COUNT;
    }
    return outcome;
}

// Tier 1's passes from SSA promotion to the optimizer's verified result, which selection reads: promotion in `promotion`,
// the 128-bit integers' halves, the wide vectors' pieces, truth simplification, threading and if-conversion in steps[6],
// --tier1-schedule=pre's order, and the optimizer, whose function goes to `output` and its analysis to `analyses` under
// `revision`. A function's own pipeline runs them (check_tier1_compile) and so does a candidate's summary, once for the
// unit (c_check_tier1_inline.c's check_tier1_inline_build), whose callers copy its result and whose own code goes on
// from it. The outcome is the first failing pass's, as check_tier1_step classifies it.
static CheckTier1Outcome check_tier1_passes(CheckTier1Lane* lane, const CheckTier1PassesInput* input, const X86Target* target, bool certify, const CheckTier1Fault* fault,
                                            Arena* promotion, Arena* output, Arena* analyses, IrVerifiedRevision* revision, CheckTier1Passes* passes)
{
    *passes = (CheckTier1Passes){ 0 };
    Arena* scratch = &lane->scratch;
    CheckTier1Outcome outcome = check_tier1_step(CHECK_TIER1_COMPILED, CHECK_TIER1_CAUSE_IR, 0, BUSTER_IR_NONE, 0, NULL);
    CheckTier1Stage stage = outcome.stage;
    const uint32_t on = check_tier1_passes_on(lane);
    // #2781: a function that has vector or mask values runs the solver and LICM on those values alone, where the
    // options don't run the pass on every value. What vector code shares is a few long-lived constants and tables,
    // built again at each use otherwise; the general registers' values, whose longer ranges the allocator spills
    // (#2719), stay as they are. One scan of the types and operations decides, so that a function without such values
    // pays that scan alone.
    // #2719's pressure policy for LICM takes the functions without such values alone, so the same scan decides it too.
    const bool simd = (on & (BUSTER_CHECK_TIER1_PASS_VECTORS | BUSTER_CHECK_TIER1_PASS_HOIST)) != 0 && ir_function_has_simd(input->function);
    const bool vectors = (on & BUSTER_CHECK_TIER1_PASS_VECTORS) != 0 && simd;
    // The solver's, in steps[7], before promotion as --tier1-gvn's is. A function it refuses or finds past its limits
    // goes on as it was; any other error is the function's.
    IrGvnResult shared = { 0 };
    bool numbered = false;
    if (vectors && !input->numbered)
    {
        IrGvnOptions options = ir_gvn_options();
        options.apply_only = true;
        options.vectors = true;
        options.validated = input->verified;
        if (!check_tier1_lane_reserve(lane, 0))
        {
            outcome = check_tier1_step(CHECK_TIER1_RESOURCE, CHECK_TIER1_CAUSE_ARENA, BUSTER_CHECK_TIER1_ARENA_RESERVE, BUSTER_IR_NONE, 0, NULL);
        }
        else
        {
            const IrCheck check = ir_optimize_gvn(input->function, &lane->steps[7], scratch, options, &shared);
            const IrError error = check.error == IR_ERROR_UNSUPPORTED || check.error == IR_ERROR_LIMIT ? IR_OK : check.error;
            outcome = check_tier1_step(CHECK_TIER1_VALUE_NUMBERING, CHECK_TIER1_CAUSE_IR, error, check.instruction, check.detail, NULL);
            outcome.dominance_checked = check.dominance_checked;
            outcome.operation = check.instruction < input->function->instruction_count ? input->function->op[check.instruction] : IR_OP_COUNT;
            numbered = check.error == IR_OK;
        }
        stage = outcome.stage;
    }
    // #3309's loop store motion, in steps[12], on the function promotion is about to take: a loop's accesses of the
    // unit's distinct objects go through private slots, which promotion then makes values of. Only a function that names
    // a listed symbol reserves the step or runs past the pass's first scan, and a body with a volatile expression keeps
    // every access (the typed stream's indirect accesses carry no flag, #2805). A function past its loop analysis'
    // limits (IR_ERROR_UNSUPPORTED) goes on as it was; any other error is the function's.
    IrStoreMotionResult motion = { 0 };
    bool moved = false;
    if (stage == CHECK_TIER1_COMPILED && (on & BUSTER_CHECK_TIER1_PASS_STORE_MOTION) != 0 && lane->symbol_bytes != NULL && !input->vectorize_volatile)
    {
        const IrFunction* unssa = numbered ? &shared.function : input->function;
        IrStoreMotionOptions options = ir_store_motion_options();
        options.symbol_bytes = lane->symbol_bytes;
        options.symbol_count = lane->symbol_bytes_count;
        if (ir_store_motion_symbols(unssa, &options))
        {
            if (!check_tier1_lane_reserve(lane, 5))
            {
                outcome = check_tier1_step(CHECK_TIER1_RESOURCE, CHECK_TIER1_CAUSE_ARENA, BUSTER_CHECK_TIER1_ARENA_RESERVE, BUSTER_IR_NONE, 0, NULL);
            }
            else
            {
                const IrCheck check = ir_store_motion(unssa, &options, &lane->steps[12], scratch, &motion);
                const IrError error = check.error == IR_ERROR_UNSUPPORTED ? IR_OK : check.error;
                outcome = check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, error, check.instruction, check.detail, NULL);
                moved = check.error == IR_OK && motion.changed;
            }
            stage = outcome.stage;
        }
    }
    IrFunction promoted = { 0 };
    // #1379: promotion checks its output only with --verify, as the pipeline's tests do. In a release compile the passes
    // below take the promoted function as promotion left it, and the optimizer's full check of its own result before
    // selection is the load-bearing one; promotion's input, an inline expansion or store motion's result, is still checked
    // first. The promoted function's CFG, which promotion builds in its arena (ssa_ir_promote_graph, from its output's
    // verification with --verify, unchecked otherwise) and which outlives the optimizer: the passes below borrow it while
    // the function is the promoted one as it was (`graph`), where each would build the same graph again; a pass that
    // changes its blocks, terminators or labels, or may, retires it, and with --verify each borrow is checked against a
    // fresh graph first (check_tier1_audit_graph).
    IrCfg promoted_graph = { 0 };
    if (stage == CHECK_TIER1_COMPILED)
    {
        // The solver's result is verified whole as it is made.
        const IrFunction* unssa = numbered ? &shared.function : input->function;
        const uint64_t mark = promotion->length;
        // Store motion's result is new: promotion checks it as it does any input that isn't known verified. One it
        // refuses or finds past its limits is dropped for the function it was made from.
        IrCheck check = ir_check(IR_ERROR_UNSUPPORTED, BUSTER_IR_NONE, 0);
        if (moved)
        {
            check = ssa_ir_promote_graph(&motion.function, false, promotion, scratch, &promoted, &promoted_graph, certify);
            moved = check.error == IR_OK;
            if (check.error == IR_ERROR_UNSUPPORTED || check.error == IR_ERROR_LIMIT)
            {
                arena_pop_to(promotion, mark);
            }
        }
        if (!moved && (check.error == IR_ERROR_UNSUPPORTED || check.error == IR_ERROR_LIMIT))
        {
            check = ssa_ir_promote_graph(unssa, numbered || input->verified, promotion, scratch, &promoted, &promoted_graph, certify);
        }
        // The pass's counts: what it looked at, and what it moved where promotion took its function (a dropped one moved
        // nothing).
        const bool dropped = motion.changed && !moved;
        uint32_t at = 0;
        for (uint32_t k = 0; k < IR_STORE_MOTION_OUTCOME_COUNT; k += 1)
        {
            passes->store_motion[at++] = dropped && k == IR_STORE_MOTION_MOVED ? 0 : motion.outcomes[k];
        }
        for (uint32_t k = 0; k < IR_STORE_MOTION_KEY_COUNT; k += 1)
        {
            passes->store_motion[at++] = dropped && k == IR_STORE_MOTION_KEY_MOVED ? 0 : motion.keys[k];
        }
        passes->store_motion[at++] = moved ? motion.loads : 0;
        passes->store_motion[at++] = moved ? motion.stores : 0;
        passes->store_motion[at++] = moved ? motion.added : 0;
        for (uint32_t k = 0; k < IR_STORE_MOTION_SINK_COUNT; k += 1)
        {
            passes->store_motion[at++] = moved ? motion.sinks[k] : 0;
        }
        passes->store_motion[at++] = moved ? motion.write_backs : 0;
        // An expansion promotion refuses or finds past its limits keeps the function's calls: the lowering is promoted
        // instead, so that inlining is never a refusal. Any other error is the expansion's.
        passes->unexpanded = input->unexpanded != NULL && (check.error == IR_ERROR_UNSUPPORTED || check.error == IR_ERROR_LIMIT);
        if (passes->unexpanded)
        {
            arena_pop_to(promotion, mark);
            unssa = input->unexpanded;
            numbered = false;
            check = ssa_ir_promote_graph(unssa, true, promotion, scratch, &promoted, &promoted_graph, certify);
        }
        passes->gvn_removed = numbered ? shared.removed : 0;
        outcome = check_tier1_step(CHECK_TIER1_PROMOTION, CHECK_TIER1_CAUSE_IR, check.error, check.instruction, check.detail, fault);
        outcome.dominance_checked = check.dominance_checked;
        outcome.operation = check.instruction < unssa->instruction_count ? unssa->op[check.instruction] : IR_OP_COUNT;
        stage = outcome.stage;
    }
    // The 128-bit integers' halves (#141, ir_wide.c), which the optimizer then takes: a function without any is the
    // promoted one itself, borrowed.
    IrWideResult wide = { 0 };
    const IrCfg* graph = stage == CHECK_TIER1_COMPILED ? &promoted_graph : NULL;
    if (stage == CHECK_TIER1_COMPILED)
    {
        const IrCheck check = ir_wide_split(&promoted, &lane->steps[6], scratch, &wide);
        outcome = check_tier1_step(CHECK_TIER1_WIDE, CHECK_TIER1_CAUSE_IR, check.error, check.instruction, check.detail, fault);
        outcome.operation = check.instruction < promoted.instruction_count ? promoted.op[check.instruction] : IR_OP_COUNT;
        stage = outcome.stage;
        graph = !wide.split && check_tier1_graph_kept(&promoted, &wide.function) ? graph : NULL;
    }
    // The 128-bit integers' frame objects in registers (#3299): the checker gives an __int128 local, parameter and
    // temporary a 16-byte object, which the lowering copies by 8-byte pieces and reads and writes whole, so that promotion
    // keeps it in memory and each operation's value went through its slot. The split makes every access of such an object
    // an 8-byte half at offset 0 or 8, which SROA (flagged: the typed stream marks every object address-taken, and SROA
    // takes one whose every use its provenance understands) splits into two I64 fields, and promotion then makes the
    // halves values. An object whose address escapes (a call's argument or result, a return's bytes) stays memory. In
    // steps[8], as --tier1-passes=+sroa's; a function SROA refuses or splits nothing of goes on as the split left it.
    if (stage == CHECK_TIER1_COMPILED && wide.split && !check_tier1_lane_reserve(lane, 1))
    {
        outcome = check_tier1_step(CHECK_TIER1_RESOURCE, CHECK_TIER1_CAUSE_ARENA, BUSTER_CHECK_TIER1_ARENA_RESERVE, BUSTER_IR_NONE, 0, NULL);
        stage = outcome.stage;
    }
    if (stage == CHECK_TIER1_COMPILED && wide.split)
    {
        IrSroaOptions options = ir_sroa_options();
        options.simd = true;
        options.flagged = true;
        IrSroaResult fields = { 0 };
        IrCheck check = ir_optimize_sroa(&wide.function, &lane->steps[8], scratch, options, &fields);
        IrFunction halves = { 0 };
        if (check.error == IR_OK && fields.split_slots != 0)
        {
            check = ssa_ir_promote_graph(&fields.function, true, promotion, scratch, &halves, NULL, certify);
            wide.function = check.error == IR_OK ? halves : wide.function;
        }
        // A refusal or a function past a pass's limits goes on as the split left it; any other error is the function's.
        const IrError error = check.error == IR_ERROR_UNSUPPORTED || check.error == IR_ERROR_LIMIT ? IR_OK : check.error;
        outcome = check_tier1_step(CHECK_TIER1_WIDE, CHECK_TIER1_CAUSE_IR, error, check.instruction, check.detail, NULL);
        stage = outcome.stage;
    }
    // The vectors wider than the target moves whole, as its widest vectors' pieces (#1624, ir_vector_split.c), in the same
    // step's arena, after the halves: a function without any is the halves' (or the promoted one) itself, borrowed.
    if (stage == CHECK_TIER1_COMPILED)
    {
        IrVectorSplitResult pieces = { 0 };
        const uint32_t piece = ir_typed_vector_piece(target->features);
        const IrCheck check = ir_vector_split(&wide.function, piece, &lane->steps[6], scratch, &pieces);
        outcome = check_tier1_step(CHECK_TIER1_WIDE, CHECK_TIER1_CAUSE_IR, check.error, check.instruction, check.detail, fault);
        outcome.operation = check.instruction < wide.function.instruction_count ? wide.function.op[check.instruction] : IR_OP_COUNT;
        stage = outcome.stage;
        graph = !pieces.split && check_tier1_graph_kept(&wide.function, &pieces.function) ? graph : NULL;
        wide.function = stage == CHECK_TIER1_COMPILED ? pieces.function : wide.function;
    }
    if (stage == CHECK_TIER1_COMPILED)
    {
        // The lane owns these columns, including the borrowed promoted columns when no wide split was needed.
        // No later consumer reads their old operands and no analysis revision has been published. Simplify before
        // optimizer preparation builds uses, then let its DCE and final SSA verification consume the new operands.
        ir_truth_simplify_rules(&wide.function, false, NULL);
    }
    if (stage == CHECK_TIER1_COMPILED)
    {
        // #2554's truth values' blocks threaded into their predecessors (ir_thread.c), in the same step's arena, before
        // if-conversion would make some of their phis selects; then the copies' tests of extended comparisons simplified
        // as the originals were, so that a copied `icmp ne (zext c), 0` is c, the branch's comparison. The result
        // borrows the input's tables, which stay live until the optimizer copies them.
        // Truth simplification above rewrote comparisons' operands alone, which no graph reads.
        IrThreadResult threaded = { 0 };
        outcome = check_tier1_audit_graph(&wide.function, graph, certify, scratch);
        IrCheck check = ir_check(IR_OK, BUSTER_IR_NONE, 0);
        if (outcome.stage == CHECK_TIER1_COMPILED)
        {
            check = ir_thread_graph(&wide.function, graph, &lane->steps[6], scratch, &threaded);
            outcome = check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, check.error, check.instruction, check.detail, fault);
        }
        outcome.operation = check.instruction < wide.function.instruction_count ? wide.function.op[check.instruction] : IR_OP_COUNT;
        stage = outcome.stage;
        if (stage == CHECK_TIER1_COMPILED && threaded.rounds != 0)
        {
            graph = NULL;
            wide.function = threaded.function;
            ir_truth_simplify(&wide.function);
        }
    }
    if (stage == CHECK_TIER1_COMPILED)
    {
        // #1382's bounded, total scalar arms become selects before any retained analysis is built. The result
        // borrows immutable tables from the promoted/wide input; all stay live until the optimizer copies them.
        IrIfConvertResult converted = { 0 };
        outcome = check_tier1_audit_graph(&wide.function, graph, certify, scratch);
        IrCheck check = ir_check(IR_OK, BUSTER_IR_NONE, 0);
        if (outcome.stage == CHECK_TIER1_COMPILED)
        {
            check = ir_if_convert_graph(&wide.function, graph, &lane->steps[6], scratch, &converted);
            outcome = check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, check.error, check.instruction, check.detail, fault);
        }
        outcome.operation = check.instruction < wide.function.instruction_count ? wide.function.op[check.instruction] : IR_OP_COUNT;
        stage = outcome.stage;
        graph = stage == CHECK_TIER1_COMPILED && converted.regions == 0 && check_tier1_graph_kept(&wide.function, &converted.function) ? graph : NULL;
        wide.function = stage == CHECK_TIER1_COMPILED ? converted.function : wide.function;
    }
    // #3298's switches whose arms only give constants (ir_switch_table.c): the dispatch's jump table holds the constants
    // and the dispatch loads its value, in steps[6] with if-conversion's result, whose arms it then leaves to the
    // optimizer's cleanup. The values live in steps[6] until the code is published (check_tier1_compile), or a summary
    // copies them (check_tier1_inline_build).
    if (stage == CHECK_TIER1_COMPILED && (on & BUSTER_CHECK_TIER1_PASS_TABLES) != 0 && input->table_count != 0)
    {
        IrSwitchTableResult switched = { 0 };
        const IrCheck check = ir_switch_tables(&wide.function, input->tables, input->table_count, &lane->steps[6], scratch, &switched);
        outcome = check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, check.error, check.instruction, check.detail, NULL);
        stage = outcome.stage;
        graph = stage == CHECK_TIER1_COMPILED && switched.converted == 0 && check_tier1_graph_kept(&wide.function, &switched.function) ? graph : NULL;
        wide.function = stage == CHECK_TIER1_COMPILED ? switched.function : wide.function;
        passes->table_values = stage == CHECK_TIER1_COMPILED ? switched.values : NULL;
        passes->tables_converted = stage == CHECK_TIER1_COMPILED ? switched.converted : 0;
    }
    // --tier1-passes=+numbering (#2719's measurement): the solver on the promoted function under the pressure policy
    // (IrGvnOptions.pressure), in steps[13], after if-conversion and before LICM, where it sees the values promotion made
    // of the locals' loads and stores. It takes the function as the passes since promotion left it (IrGvnOptions.validated),
    // as they do: with --verify, promotion verified it, and the optimizer checks its input (#1379). A function where nothing
    // merges goes on as it was, borrowed; one it refuses or finds past
    // its limits too; any other error is the function's.
    if (stage == CHECK_TIER1_COMPILED && (on & BUSTER_CHECK_TIER1_PASS_NUMBERING) != 0)
    {
        if (!check_tier1_lane_reserve(lane, 6))
        {
            outcome = check_tier1_step(CHECK_TIER1_RESOURCE, CHECK_TIER1_CAUSE_ARENA, BUSTER_CHECK_TIER1_ARENA_RESERVE, BUSTER_IR_NONE, 0, NULL);
        }
        else
        {
            IrGvnOptions options = ir_gvn_options();
            options.apply_only = true;
            options.pressure = true;
            options.validated = true;
            IrGvnResult numbered_ssa = { 0 };
            const IrCheck check = ir_optimize_gvn(&wide.function, &lane->steps[13], scratch, options, &numbered_ssa);
            const IrError error = check.error == IR_ERROR_UNSUPPORTED || check.error == IR_ERROR_LIMIT ? IR_OK : check.error;
            outcome = check_tier1_step(CHECK_TIER1_VALUE_NUMBERING, CHECK_TIER1_CAUSE_IR, error, check.instruction, check.detail, NULL);
            outcome.dominance_checked = check.dominance_checked;
            outcome.operation = check.instruction < wide.function.instruction_count ? wide.function.op[check.instruction] : IR_OP_COUNT;
            graph = outcome.stage == CHECK_TIER1_COMPILED && check.error == IR_OK && !check_tier1_graph_kept(&wide.function, &numbered_ssa.function) ? NULL : graph;
            wide.function = outcome.stage == CHECK_TIER1_COMPILED && check.error == IR_OK ? numbered_ssa.function : wide.function;
            passes->gvn_removed += check.error == IR_OK ? numbered_ssa.removed : 0;
        }
        stage = outcome.stage;
    }
    // Loop-invariant motion, in steps[9], before the optimizer, whose dead-code removal, CFG cleanup and final
    // verification then take its result: every value's with --tier1-passes=+licm (#139's measurement), or #2781's, the
    // vector and mask values' and their operands', in a function that has such values, or by default (HOIST) #2719's
    // pressure policy in a function that has no such value, where its screen finds a loop that may hold no call
    // (IrLicmOptions.pressure: what pays for the register it holds, in loops without calls). It takes the function as the
    // passes since promotion left it (IrLicmOptions.validated), as they do; its motion checks the moved values' operands
    // (#2831), and the optimizer verifies its own result either way. A function it refuses
    // (IR_ERROR_UNSUPPORTED: the constructs ir_optimize_licm.c names) goes on as it was; any other error is the function's.
    const bool everywhere = (on & BUSTER_CHECK_TIER1_PASS_LICM) != 0;
    const bool hoist = stage == CHECK_TIER1_COMPILED && !everywhere && !simd && (on & BUSTER_CHECK_TIER1_PASS_HOIST) != 0 && ir_licm_pressure_screen(&wide.function, scratch);
    if (stage == CHECK_TIER1_COMPILED && (everywhere || vectors || hoist))
    {
        IrLicmOptions options = ir_licm_options();
        options.vectors = !everywhere && vectors;
        options.pressure = hoist;
        options.validated = true;
        options.graph = graph;
        IrLicmResult moved = { 0 };
        if (!everywhere && !check_tier1_lane_reserve(lane, 2))
        {
            outcome = check_tier1_step(CHECK_TIER1_RESOURCE, CHECK_TIER1_CAUSE_ARENA, BUSTER_CHECK_TIER1_ARENA_RESERVE, BUSTER_IR_NONE, 0, NULL);
        }
        else
        {
            outcome = check_tier1_audit_graph(&wide.function, graph, certify, scratch);
            const IrCheck check = outcome.stage == CHECK_TIER1_COMPILED ? ir_optimize_licm(&wide.function, &lane->steps[9], scratch, options, &moved) : ir_check(IR_OK, BUSTER_IR_NONE, 0);
            const IrError error = check.error == IR_ERROR_UNSUPPORTED ? IR_OK : check.error;
            outcome = outcome.stage == CHECK_TIER1_COMPILED ? check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, error, check.instruction, check.detail, NULL) : outcome;
            outcome.operation = check.instruction < wide.function.instruction_count ? wide.function.op[check.instruction] : IR_OP_COUNT;
            graph = outcome.stage == CHECK_TIER1_COMPILED && check.error == IR_OK && (moved.moved != 0 || !check_tier1_graph_kept(&wide.function, &moved.function)) ? NULL : graph;
            wide.function = outcome.stage == CHECK_TIER1_COMPILED && check.error == IR_OK ? moved.function : wide.function;
            passes->licm_moved = check.error == IR_OK ? moved.moved : 0;
        }
        stage = outcome.stage;
    }
    // The loop vectorizer (#2743, on by default: --tier1-passes=-vectorize turns it off), in steps[10], after LICM and
    // before the optimizer, whose SCCP, dead-code removal, CFG cleanup and final verification take its result (its scalar loops
    // and its vector ones alike). A function without a loop it takes goes on as it was, borrowed.
    const bool vectorize = stage == CHECK_TIER1_COMPILED && (on & BUSTER_CHECK_TIER1_PASS_VECTORIZE) != 0 && !input->vectorize_volatile &&
                           wide.function.block_count > 1 && wide.function.label_count == 0 &&
                           (lane->steps[10].base != 0 || ir_vectorize_candidate(&wide.function));
    if (vectorize && !check_tier1_lane_reserve(lane, 3))
    {
        outcome = check_tier1_step(CHECK_TIER1_RESOURCE, CHECK_TIER1_CAUSE_ARENA, BUSTER_CHECK_TIER1_ARENA_RESERVE, BUSTER_IR_NONE, 0, NULL);
        stage = outcome.stage;
    }
    if (vectorize && stage == CHECK_TIER1_COMPILED)
    {
        IrVectorizeResult vectorized = { 0 };
        check_tier1_lane_target(lane, target);
        const IrVectorizeOptions options = { .target = lane->vectorize };
        const IrCheck check = ir_vectorize_loops(&wide.function, &options, &lane->steps[10], scratch, &vectorized);
        outcome = check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, check.error, check.instruction, check.detail, NULL);
        outcome.operation = check.instruction < wide.function.instruction_count ? wide.function.op[check.instruction] : IR_OP_COUNT;
        stage = outcome.stage;
        graph = vectorized.changed ? NULL : graph;
        wide.function = stage == CHECK_TIER1_COMPILED && vectorized.changed ? vectorized.function : wide.function;
        const uint32_t counts[BUSTER_CHECK_TIER1_VECTORIZE_COUNTS] = {
            vectorized.loops,
            vectorized.vectorized,
            vectorized.widths[0],
            vectorized.widths[1],
            vectorized.widths[2],
            vectorized.reductions,
            vectorized.guards,
        };
        memcpy(passes->vectorize, counts, sizeof(counts));
        memcpy(passes->vectorize + 7, vectorized.refused, sizeof(vectorized.refused));
    }
    // --tier1-passes=+unroll (#2755's measurement): counted innermost loops unrolled, in steps[11], after if-conversion,
    // LICM and the loop vectorizer, before the sink and the optimizer, whose SCCP, dead-code removal and merges clean the
    // copies up. A function past the loop analysis' limits (IR_ERROR_UNSUPPORTED) goes on as it was; any other error is
    // the function's.
    if (stage == CHECK_TIER1_COMPILED && (on & BUSTER_CHECK_TIER1_PASS_UNROLL) != 0 && !input->summary)
    {
        IrUnrollOptions options = ir_unroll_options();
        IrUnrollResult unrolled = { 0 };
        const IrCheck check = ir_optimize_unroll(&wide.function, &lane->steps[11], scratch, options, &unrolled);
        const IrError error = check.error == IR_ERROR_UNSUPPORTED ? IR_OK : check.error;
        outcome = check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, error, check.instruction, check.detail, NULL);
        outcome.operation = check.instruction < wide.function.instruction_count ? wide.function.op[check.instruction] : IR_OP_COUNT;
        stage = outcome.stage;
        graph = stage == CHECK_TIER1_COMPILED && check.error == IR_OK && (unrolled.outcomes[IR_UNROLL_UNROLLED] != 0 || !check_tier1_graph_kept(&wide.function, &unrolled.function)) ? NULL : graph;
        wide.function = stage == CHECK_TIER1_COMPILED && check.error == IR_OK ? unrolled.function : wide.function;
        for (uint32_t k = 0; check.error == IR_OK && k < IR_UNROLL_OUTCOME_COUNT; k += 1)
        {
            passes->unroll_outcomes[k] = (uint16_t)(unrolled.outcomes[k] < UINT16_MAX ? unrolled.outcomes[k] : UINT16_MAX);
        }
        passes->unroll_copies = check.error == IR_OK ? unrolled.copies : 0;
        passes->unroll_reductions = check.error == IR_OK ? unrolled.reductions : 0;
        passes->unroll_added = check.error == IR_OK ? unrolled.added : 0;
    }
    // --tier1-schedule=pre (#172): each block's instructions reordered on the same owned columns, before the optimizer's
    // final verification, which then covers the new order. No room for the pass's scratch is a resource failure.
    if (stage == CHECK_TIER1_COMPILED && lane->schedule == BUSTER_CHECK_TIER1_SCHEDULE_PRE)
    {
        // With --verify, the original columns and the permutation, which the scalar reference checks.
        const uint64_t mark = scratch->length;
        Tier1ScheduleIrOriginal original = { 0 };
        uint32_t* order = certify ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)wide.function.instruction_count + 1) : 0;
        uint32_t* place = certify ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)wide.function.instruction_count + 1) : 0;
        const bool copied = !certify || (order != 0 && place != 0 && tier1_schedule_ir_copy(&wide.function, scratch, &original));
        Tier1ScheduleIrStats schedule_stats = { 0 };
        IrError error = copied ? tier1_schedule_ir_function(&wide.function, scratch, order, &schedule_stats) : IR_ERROR_MEMORY;
        error = error == IR_OK && certify && !tier1_schedule_ir_verify(&original, &wide.function, order, place) ? IR_ERROR_STRUCTURE : error;
        arena_pop_to(scratch, mark);
        outcome = check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, error, BUSTER_IR_NONE, 0, NULL);
        stage = outcome.stage;
        passes->pre_blocks = schedule_stats.segments;
        passes->pre_moved = schedule_stats.moved;
        graph = NULL;
    }
    // #2818: only pieces that survived SROA/promotion are widened, before the sink and final DCE/verification.
    // A cached summary stays scalar for its callers' SROA; its own code pairs in check_tier1_finish_own.
    if (stage == CHECK_TIER1_COMPILED && !input->summary)
    {
        uint32_t copy_pairs = 0;
        const IrError error = ir_copy_pair(&wide.function, scratch, &copy_pairs);
        outcome = check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, error, BUSTER_IR_NONE, 0, NULL);
        stage = outcome.stage;
        graph = copy_pairs == 0 ? graph : NULL;
    }
    if (stage == CHECK_TIER1_COMPILED)
    {
        outcome = check_tier1_sink_optimize(lane, &wide.function, graph, certify, fault, output, analyses, revision, passes);
    }
    return outcome;
}


// A candidate's own code from its summary (#2541): the summary skipped --tier1-passes=+unroll (#2755), so its callers
// unroll what they expand once and its size remains the loop's own. It also skipped COPY pairing (#2818), so callers'
// SROA still sees scalar pieces. The summary stays immutable: the unroller owns its columns in steps[11]; otherwise
// only a function with marked i64 load candidates copies the columns that pairing and sinking change into steps[6].
// A changed function takes the sink and final optimizer into steps[2]/steps[3] under its own revision. Rerunning the
// whole pipeline instead (no summary) made -c of sqlite3.c 23% slower.
static CheckTier1Outcome check_tier1_finish_own(CheckTier1Lane* lane, bool certify, const CheckTier1Fault* fault, IrVerifiedRevision* revision, CheckTier1Passes* passes)
{
    IrFunction function = passes->optimized.function;
    bool changed = false;
    CheckTier1Outcome outcome = check_tier1_step(CHECK_TIER1_COMPILED, CHECK_TIER1_CAUSE_IR, 0, BUSTER_IR_NONE, 0, NULL);
    if ((check_tier1_passes_on(lane) & BUSTER_CHECK_TIER1_PASS_UNROLL) != 0)
    {
        const IrUnrollOptions options = ir_unroll_options();
        IrUnrollResult unrolled = { 0 };
        const IrCheck check = ir_optimize_unroll(&function, &lane->steps[11], &lane->scratch, options, &unrolled);
        const IrError error = check.error == IR_ERROR_UNSUPPORTED ? IR_OK : check.error;
        outcome = check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, error, check.instruction, check.detail, NULL);
        for (uint32_t k = 0; check.error == IR_OK && k < IR_UNROLL_OUTCOME_COUNT; k += 1)
        {
            passes->unroll_outcomes[k] = (uint16_t)(unrolled.outcomes[k] < UINT16_MAX ? unrolled.outcomes[k] : UINT16_MAX);
        }
        passes->unroll_copies = check.error == IR_OK ? unrolled.copies : 0;
        passes->unroll_reductions = check.error == IR_OK ? unrolled.reductions : 0;
        passes->unroll_added = check.error == IR_OK ? unrolled.added : 0;
        changed = check.error == IR_OK && unrolled.outcomes[IR_UNROLL_UNROLLED] != 0;
        function = changed ? unrolled.function : function;
    }
    if (outcome.stage == CHECK_TIER1_COMPILED && ir_copy_pair_candidates(&function))
    {
        if (!changed)
        {
            Tier1ScheduleIrOriginal copy = { 0 };
            const bool copied = tier1_schedule_ir_copy(&function, &lane->steps[6], &copy);
            outcome = check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, copied ? IR_OK : IR_ERROR_MEMORY, BUSTER_IR_NONE, 0, NULL);
            function = copied ? copy.function : function;
        }
        if (outcome.stage == CHECK_TIER1_COMPILED)
        {
            uint32_t copy_pairs = 0;
            const IrError error = ir_copy_pair(&function, &lane->scratch, &copy_pairs);
            outcome = check_tier1_step(CHECK_TIER1_OPTIMIZATION, CHECK_TIER1_CAUSE_IR, error, BUSTER_IR_NONE, 0, NULL);
            changed |= copy_pairs != 0;
        }
    }
    if (outcome.stage == CHECK_TIER1_COMPILED && changed)
    {
        *revision = (IrVerifiedRevision){ 0 };
        outcome = check_tier1_sink_optimize(lane, &function, NULL, certify, fault, &lane->steps[2], &lane->steps[3], revision, passes);
    }
    return outcome;
}

#include "c_check_tier1_inline.c"

static CheckTier1Outcome check_tier1_compile(CheckTier1Lane* lane, const Tier0Function* function, uint8_t result_class, const X86Target* target, bool scalar,
                                             bool rematerialize, bool gvn, bool certify, bool sources, Arena* output, EmittedCode* code,
                                             CheckTier1Counts* counts, const CheckTier1Fault* fault)
{
    *code = (EmittedCode){ 0 };
    *counts = (CheckTier1Counts){ 0 };
    // Passes requested on every body reserve their arenas up front.
    const uint32_t on = check_tier1_passes_on(lane);
    const bool sroa = (on & BUSTER_CHECK_TIER1_PASS_SROA) != 0;
    lane->preserve_local_storage = BUSTER_TIER1_PRIVATE_VALUES && (gvn || sroa);
    // Vectorization reserves bit 3 at the first candidate loop, and store motion bit 5 at the first listed symbol.
    const uint8_t optional = (uint8_t)((gvn ? 1u : 0) | (sroa ? 2u : 0) | ((on & BUSTER_CHECK_TIER1_PASS_LICM) != 0 ? 4u : 0) |
                                       ((on & BUSTER_CHECK_TIER1_PASS_UNROLL) != 0 ? 16u : 0));
    CheckTier1Outcome outcome = check_tier1_step(CHECK_TIER1_RESOURCE, CHECK_TIER1_CAUSE_ARENA,
                                                check_tier1_lane_prepare(lane, optional) ? 0 : BUSTER_CHECK_TIER1_ARENA_RESERVE, BUSTER_IR_NONE, 0, fault);
    CheckTier1Stage stage = outcome.stage;
    Arena* scratch = &lane->scratch;
    const IrType result_type = result_class == UINT8_MAX ? IR_VOID : (IrType)ir_typed_types[result_class];
    IrFunction lowered = { 0 };
    // A caller of a function that returns twice (#1847, Tier0Function.calls_returns_twice) is Tier 0's: Tier 1 shares
    // call-save rows and spill slots among values whose ranges don't meet on the CFG, which has no edge from a longjmp
    // back to the call, so a second return would read another value's bytes. Its IR lowers as any other's.
    if (stage == CHECK_TIER1_COMPILED && function->calls_returns_twice)
    {
        outcome = check_tier1_failure(CHECK_TIER1_LOWERING, CHECK_TIER1_CAUSE_ADMISSION, BUSTER_CHECK_TIER1_RETURNS_TWICE, UINT32_MAX, 0);
        stage = outcome.stage;
    }
    // So is a function the stack protector guards (#3558, Tier0Function.stack_protector): Tier 1's frame has no guard yet,
    // and Tier 0's does.
    if (stage == CHECK_TIER1_COMPILED && function->stack_protector == BUSTER_TIER0_GUARD_ON)
    {
        outcome = check_tier1_failure(CHECK_TIER1_LOWERING, CHECK_TIER1_CAUSE_ADMISSION, BUSTER_CHECK_TIER1_GUARDED, UINT32_MAX, 0);
        stage = outcome.stage;
    }
    // So is a function with cleanup landing pads (#4701, Tier0Function.eh_pads): Tier 1's lowering refuses their
    // exception-object entries, and the pads are Tier 0 code with the LSDA the emission writes for it.
    if (stage == CHECK_TIER1_COMPILED && function->eh_pads)
    {
        outcome = check_tier1_failure(CHECK_TIER1_LOWERING, CHECK_TIER1_CAUSE_ADMISSION, BUSTER_CHECK_TIER1_EH_PADS, UINT32_MAX, 0);
        stage = outcome.stage;
    }
    // So is a function whose indirect branches' targets are marked (#3570, Tier0Function.branch_tracking) where it has
    // labels (a label's address, a jump table) or calls __builtin_setjmp: Tier 0 marks them (tier0_mark_branches), and
    // Tier 1's code has no marks yet. Its entry's endbr64 is the emission's, either tier's.
    if (stage == CHECK_TIER1_COMPILED && function->branch_tracking && (function->label_count != 0 || function->returns_twice))
    {
        outcome = check_tier1_failure(CHECK_TIER1_LOWERING, CHECK_TIER1_CAUSE_ADMISSION, BUSTER_CHECK_TIER1_TRACKED, UINT32_MAX, 0);
        stage = outcome.stage;
    }
    // A candidate whose summary is ready (#2541, c_check_tier1_inline.c's check_tier1_inline_own) goes on from it to
    // selection: the summary was its lowering, its calls' expansion and Tier 1's passes (check_tier1_passes), done once
    // for the unit. Not with source rows, which the summary has none of, the solver or --tier1-passes=+sroa, which run
    // before promotion, or a fault, which may be any pass's.
    const CheckTier1Inline* inlining = lane->inlining;
    const uint64_t body = inlining != NULL ? (uint64_t)(function - inlining->lowered->functions) : UINT64_MAX;
    const bool member = inlining != NULL && function >= inlining->lowered->functions && body < inlining->program->body_count;
    CheckTier1Passes passes = { 0 };
    uint32_t inlined_calls = 0;
    // The body's jump tables, where #3298's pass may make a switch's of values (check_tier1_switch_tables), the same list
    // a candidate's summary converts them by (check_tier1_inline_build).
    uint32_t table_count = 0;
    uint32_t table_first = 0;
    const IrSwitchTable* tables = stage == CHECK_TIER1_COMPILED && (on & BUSTER_CHECK_TIER1_PASS_TABLES) != 0 ?
                                      check_tier1_switch_tables(lane->lowered, lane->emitting_body, function, scratch, &table_count, &table_first) :
                                      NULL;
    const bool ready = stage == CHECK_TIER1_COMPILED && member && !function->calls_returns_twice && !sources && !gvn && !sroa && fault == NULL &&
                       check_tier1_inline_own(lane, (uint32_t)body, scalar, certify, &passes, &inlined_calls);
    // A candidate whose callers should expand every call of it makes no code now (#2541 step 2, check_tier1_inline_held):
    // it waits for the emission's last pass, which makes it where some emitted code still refers to it.
    if (ready && check_tier1_inline_held(lane, (uint32_t)body, target))
    {
        outcome = (CheckTier1Outcome){ .held = true };
        stage = CHECK_TIER1_STAGE_COUNT;
    }
    // But one that takes, returns or passes a by-value aggregate (#3311: its own ABI records, or its calls' aggregates'
    // metadata) makes its code by the whole pipeline: its summary keeps those aggregates for its callers' expansions, and
    // its own code passes them as scalars (ir_sroa_scalarize, ir_sroa_scalarize_calls), which only the own pipeline runs.
    const bool aggregates = ir_typed_own_records(function) || function->argument_sizes != NULL || function->call_result_objects != NULL;
    const bool own = ready && !aggregates;
    if (ready && !own)
    {
        passes = (CheckTier1Passes){ 0 };
        inlined_calls = 0;
    }
    if (stage == CHECK_TIER1_COMPILED && !own)
    {
        // A vector wider than the target moves whole is taken, and split below (#1624).
        const IrCheck check = check_tier1_lower_body(lane, function, result_type, function->symbol_count, target->features,
                                                          &lane->steps[0], scratch, &lowered, sources);
        outcome = check_tier1_step(CHECK_TIER1_LOWERING, CHECK_TIER1_CAUSE_IR, check.error, check.instruction, check.detail, fault);
        outcome.dominance_checked = check.dominance_checked;
        stage = outcome.stage;
    }
    // The calls of the unit's candidates expanded from their offers, and the aggregates' slots split (#1282, #2541,
    // c_check_tier1_inline.c), in steps[4] and steps[5]: what the solver and promotion take in place of the lowering.
    IrFunction expanded = { 0 };
    check_tier1_work_enter(&lane->working, CHECK_TIER1_WORK_EXPAND);
    // Whether `lowered` is verified: the lowering is as it is made, and an expansion SROA took is by SROA; another
    // expansion isn't until promotion.
    bool lowered_verified = true;
    const IrFunction original = lowered;
    bool expanded_verified = true;
    bool vectorize_volatile = lane->vectorize_volatile != NULL && lane->vectorize_volatile[lane->emitting_body] != 0;
    // Whether the expansion ran, and with it SROA where the function has aggregates (check_tier1_inline_expand).
    bool expanding = false;
    if (stage == CHECK_TIER1_COMPILED && !own && member &&
        check_tier1_inline(lane, (uint32_t)body, &lowered, target, scalar, certify, &expanded, &inlined_calls, &expanded_verified, &vectorize_volatile, &expanding))
    {
        lowered = expanded;
        lowered_verified = expanded_verified;
    }
    // #3311: a function that takes or returns an aggregate by value (its own ABI records) that no expansion took: SROA
    // with its widening, in steps[5] (the expansion's SROA's, unused without one), so that its register-class
    // aggregates' eightbytes stay out of memory. A body it refuses goes on as it was; any other error is the body's.
    // Its calls' register-class aggregate arguments as their parts' scalars first (#3311, ir_sroa_scalarize_calls), so
    // that the objects they passed no longer escape and SROA takes them, even where the expansion ran it already.
    uint32_t scalar_arguments = 0;
    if (stage == CHECK_TIER1_COMPILED && !own && lowered.abi_call_count != 0)
    {
        IrFunction calls = { 0 };
        const IrError error = ir_sroa_scalarize_calls(&lowered, &lane->steps[5], scratch, &calls, &scalar_arguments);
        outcome = check_tier1_step(CHECK_TIER1_LOWERING, CHECK_TIER1_CAUSE_IR, error, BUSTER_IR_NONE, 0, NULL);
        stage = outcome.stage;
        if (error == IR_OK && scalar_arguments != 0)
        {
            lowered = calls;
            lowered_verified = false;
        }
    }
    // #3641: a non-inlined body's vector literals need the same construction pass as an expanded body. The source's
    // vector flag excludes COPY's synthetic vector pieces, and functions without slots have no private construction.
    const bool vector_construction = check_tier1_vector_construction(target->features);
    const bool vector_slots = stage == CHECK_TIER1_COMPILED && !own && !sroa && !expanding && vector_construction &&
                              function->vectors && lowered.slot_count != 0 && ir_function_has_vectors(&lowered);
    if (stage == CHECK_TIER1_COMPILED && !own && !sroa && ((!expanding && lowered.parameter_passed != 0) || scalar_arguments != 0 || vector_slots))
    {
        IrSroaOptions options = ir_sroa_options();
        options.simd = true;
        options.flagged = true;
        options.widen = true;
        options.construct = vector_construction;
        IrSroaResult split = { 0 };
        const IrCheck check = ir_optimize_sroa(&lowered, &lane->steps[5], scratch, options, &split);
        const IrError error = check.error == IR_ERROR_UNSUPPORTED ? IR_OK : check.error;
        outcome = check_tier1_step(CHECK_TIER1_LOWERING, CHECK_TIER1_CAUSE_IR, error, check.instruction, check.detail, NULL);
        outcome.operation = check.instruction < lowered.instruction_count ? lowered.op[check.instruction] : IR_OP_COUNT;
        stage = outcome.stage;
        if (check.error == IR_OK && (split.split_slots != 0 || split.assembled != 0 || split.widened_slots != 0))
        {
            // SROA verifies its input as it prepares and its output as it ends.
            lowered = split.function;
            lowered_verified = true;
        }
    }
    // --tier1-passes=+sroa (#139's measurement): SROA on every body, the expansion where there is one, in steps[8], with
    // the inlining's options (#1282's simd and flagged), before the solver and promotion. A body it refuses
    // (IR_ERROR_UNSUPPORTED) goes on as it was; any other error is the body's, as the solver's are.
    uint32_t sroa_split = 0;
    if (stage == CHECK_TIER1_COMPILED && sroa)
    {
        IrSroaOptions options = ir_sroa_options();
        options.simd = true;
        options.flagged = true;
        options.widen = true;
        options.construct = vector_construction;
        IrSroaResult split = { 0 };
        const IrCheck check = ir_optimize_sroa(&lowered, &lane->steps[8], scratch, options, &split);
        const IrError error = check.error == IR_ERROR_UNSUPPORTED ? IR_OK : check.error;
        outcome = check_tier1_step(CHECK_TIER1_LOWERING, CHECK_TIER1_CAUSE_IR, error, check.instruction, check.detail, NULL);
        outcome.operation = check.instruction < lowered.instruction_count ? lowered.op[check.instruction] : IR_OP_COUNT;
        stage = outcome.stage;
        if (check.error == IR_OK)
        {
            // SROA verifies its input as it prepares and its output as it ends.
            lowered = split.function;
            lowered_verified = true;
            sroa_split = split.split_slots;
        }
    }
    // #3311: the function's own register-class aggregate parameters and its one-eightbyte result as the scalars the
    // convention passes them as (ir_sroa_scalarize), after SROA left them only their eightbytes' loads and stores; in
    // steps[5], after what SROA or the expansion put there. Never a candidate's summary, which its callers expand. The
    // result is verified by promotion.
    uint32_t scalar_parameters = 0;
    uint32_t scalar_results = 0;
    if (stage == CHECK_TIER1_COMPILED && !own && lowered.parameter_passed != 0)
    {
        IrFunction scalars = { 0 };
        const IrError error = ir_sroa_scalarize(&lowered, &lane->steps[5], scratch, &scalars, &scalar_parameters, &scalar_results);
        outcome = check_tier1_step(CHECK_TIER1_LOWERING, CHECK_TIER1_CAUSE_IR, error, BUSTER_IR_NONE, 0, NULL);
        stage = outcome.stage;
        if (error == IR_OK && (scalar_parameters != 0 || scalar_results != 0))
        {
            lowered = scalars;
            lowered_verified = false;
        }
    }
    // #866's congruence solver, before promotion, so that promotion's phi placement decides what its merged values
    // need: on promoted SSA its class representatives lengthen live ranges across blocks, which Tier 1's allocation then
    // pays for in moves and spills. Its rewritten function is verified. Like the other stages, only an explicit
    // capability refusal permits Tier 0 fallback; resource or invariant failures retain their original IrCheck.
    IrGvnResult gvn_result = { 0 };
    bool gvn_applied = false;
    if (stage == CHECK_TIER1_COMPILED && gvn)
    {
        IrGvnOptions options = ir_gvn_options();
        options.apply_only = true;
        options.validated = lowered_verified;
        const IrCheck check = ir_optimize_gvn(&lowered, &lane->steps[7], scratch, options, &gvn_result);
        outcome = check_tier1_step(CHECK_TIER1_VALUE_NUMBERING, CHECK_TIER1_CAUSE_IR, check.error, check.instruction, check.detail, fault);
        outcome.dominance_checked = check.dominance_checked;
        outcome.operation = check.instruction < lowered.instruction_count ? lowered.op[check.instruction] : IR_OP_COUNT;
        stage = outcome.stage;
        gvn_applied = stage == CHECK_TIER1_COMPILED;
    }
    const IrFunction* unssa = gvn_applied ? &gvn_result.function : &lowered;
    // The passes from promotion to the optimizer (check_tier1_passes), or a candidate's own summary's, which ran them.
    IrVerifiedRevision revision = { 0 };
    check_tier1_work_enter(&lane->working, CHECK_TIER1_WORK_PASSES);
    if (stage == CHECK_TIER1_COMPILED && !own)
    {
        // GVN's result and the lowering's are each verified whole as they're made, so promotion doesn't verify them again
        // (#1379); an inlined expansion it does, but where SROA took and verified it.
        const CheckTier1PassesInput input = {
            .function = unssa,
            .verified = gvn_applied || lowered_verified,
            .unexpanded = !gvn_applied && inlined_calls != 0 ? &original : NULL,
            .numbered = gvn_applied,
            .vectorize_volatile = vectorize_volatile,
            .tables = tables,
            .table_count = table_count,
        };
        outcome = check_tier1_passes(lane, &input, target, certify, fault, &lane->steps[1], &lane->steps[2], &lane->steps[3], &revision, &passes);
        stage = outcome.stage;
        inlined_calls = passes.unexpanded ? 0 : inlined_calls;
    }
    else if (stage == CHECK_TIER1_COMPILED)
    {
        // The summary's function and analysis, which nothing writes: this revision is theirs.
        revision.function = &passes.optimized.function;
        revision.number = 1;
        passes.analysis.owner = &revision;
        passes.analysis.revision = revision.number;
        // The summary skipped unrolling and COPY pairing; only its own code takes these final steps.
        outcome = check_tier1_finish_own(lane, certify, fault, &revision, &passes);
        stage = outcome.stage;
    }
    const IrVerifiedAnalysis analysis = passes.analysis;
    const uint32_t pre_blocks = passes.pre_blocks;
    const uint32_t pre_moved = passes.pre_moved;
    const uint32_t sunk = passes.sunk;
    // #866's congruence solver's result, if it ran, is `unssa`; `ir` is what the plan below reads.
    const IrFunction* ir = &passes.optimized.function;
    check_tier1_work_enter(&lane->working, CHECK_TIER1_WORK_SELECT);
    if (stage == CHECK_TIER1_COMPILED && lane->working.work != NULL)
    {
        lane->working.work->rows = ir->instruction_count;
    }
    if (stage == CHECK_TIER1_COMPILED)
    {
        const bool current = ir_verified_current(&analysis, &revision, ir);
        outcome = check_tier1_step(CHECK_TIER1_ANALYSIS, CHECK_TIER1_CAUSE_IR, current ? 0 : IR_ERROR_METADATA, BUSTER_IR_NONE, 0,
                                   fault != NULL && fault->cause == CHECK_TIER1_CAUSE_IR ? fault : NULL);
        stage = outcome.stage;
    }
    if (stage == CHECK_TIER1_COMPILED)
    {
        // The optimizer's rewrite owns all supported columns, including labels, calls and ABI side tables. Lowered,
        // GVN's rewritten function (steps[7], when enabled), promoted IR and its 128-bit integers' halves (steps[6]) may
        // borrow from each other, but none is a dependency of the optimized function. Reuse lowered and promoted arenas
        // for the plan and emitted records; retain optimized IR and analyses through emission.
        arena_pop_to(&lane->steps[0], 0);
        arena_pop_to(&lane->steps[1], 0);
    }
    Tier1SelectPlan plan = { 0 };
    if (stage == CHECK_TIER1_COMPILED)
    {
        const IrDominance dominance = {
            .enter = analysis.dominators.preorder,
            .leave = analysis.dominators.subtree_end,
            .block_count = analysis.dominators.block_count,
        };
        uint32_t node = BUSTER_IR_NONE;
        // Full final SSA verification produced this exact revision and these intervals. No intervening pass mutates
        // it; the revision and both owners remain live until selection and emission have finished (#1055). The plan
        // folds an unsigned I64's load where the emission's target has the conversion's memory form (#3767), and a
        // floating load into its truncation to an unsigned I64 where it has vcvttss2usi's or vcvttsd2usi's (#4235).
        check_tier1_lane_target(lane, target);
        const uint8_t unsigned_qword_forms = tier1_select_unsigned_qword_forms(lane->allowed);
        const Tier1SelectError selected = tier1_select_plan_verified(ir, &dominance, function->symbol_access, function->symbol_count, unsigned_qword_forms, &lane->steps[0], scratch, &plan, &node);
        const uint32_t refused = node < ir->instruction_count ? ir->op[node] : IR_OP_COUNT;
        outcome = check_tier1_step(CHECK_TIER1_SELECTION, CHECK_TIER1_CAUSE_SELECTION, selected, node, 0, fault);
        outcome.operation = refused;
        outcome.call_kinds = selected == TIER1_SELECT_ERROR_UNSUPPORTED ? check_tier1_call_kinds(ir, node) : 0;
        stage = outcome.stage;
    }
    Tier1EmitResult emitted = { 0 };
    uint32_t sweep = 0;
    check_tier1_work_enter(&lane->working, CHECK_TIER1_WORK_EMIT);
    if (stage == CHECK_TIER1_COMPILED)
    {
        Tier1EmitDiagnostic diagnostic = { 0 };
        // The frame pointer the options ask for (#177, Tier0Function.frame_pointer), as Tier 0's frame keeps it, and
        // stack-clash protection's probes (Tier0Function.probe_stack): the prologue's and the dynamic allocations'.
        const Tier1EmitOptions options = {
            .diagnostic = &diagnostic,
            .register_mask = tier1_liveness_register_mask(),
            .frame_flags = (function->frame_pointer != BUSTER_TIER0_FRAME_POINTER_NONE ? BUSTER_TIER1_FRAME_KEEP_POINTER : 0) |
                           (function->probe_stack ? BUSTER_TIER1_FRAME_PROBE_STACK : 0),
            .omit_leaf_frame_pointer = function->frame_pointer == BUSTER_TIER0_FRAME_POINTER_NON_LEAF,
            .rematerialize = rematerialize,
            // #2610's carried call-save rows and owed loads, where --tier1-passes=+carry asks for them.
            .carry = (check_tier1_passes_on(lane) & BUSTER_CHECK_TIER1_PASS_CARRY) != 0,
            .symbol_access = function->symbol_access,
            .symbol_count = function->symbol_count,
            // The optimized function's dominator tree (#2611), current for the planned revision (ir_verified_current).
            .dominators = &analysis.dominators,
            .certify = certify,
            .sources = sources,
        };
        uint32_t node = BUSTER_IR_NONE;
        // --tier1-sweeps=back (#4410): the sweeps first, and the CFG consumer for a function they refuse or fail on,
        // from the same plan and arenas, which the sweeps leave as they found them.
        Tier1SweepOutcome swept = { 0 };
        const uint32_t sweep_first = (uint32_t)(lane->sweeps_debug >> 16) & BUSTER_CHECK_TIER1_SWEEPS_DEBUG_BODIES;
        const uint32_t sweep_last = (uint32_t)(lane->sweeps_debug >> 40);
        const bool sweeping = lane->sweeps == BUSTER_CHECK_TIER1_SWEEPS_BACK && lane->emitting_body >= sweep_first && lane->emitting_body <= sweep_last;
        Tier1EmitError error = sweeping ? tier1_sweep_function(&plan, &analysis.cfg, &options, lane->allowed, &lane->steps[1], scratch, &emitted, &node, (uint32_t)(lane->sweeps_debug & UINT16_MAX), &swept) :
                                          TIER1_EMIT_UNSUPPORTED;
        sweep = lane->sweeps != BUSTER_CHECK_TIER1_SWEEPS_BACK ? 0 : !sweeping ? 1 + (uint32_t)TIER1_SWEEP_OPTION : error == TIER1_EMIT_OK ? 1 : error == TIER1_EMIT_UNSUPPORTED && swept.refusal != TIER1_SWEEP_TAKEN ? 1 + (uint32_t)swept.refusal : BUSTER_CHECK_TIER1_SWEEP_OUTCOMES;
        // A prototype's aid (#4410): the sweeps' own failures, each with the line of tier1_sweep.c that found it, and with
        // BUSTER_TIER1_SWEEP_TRACE=2 the function.
        const char* trace = sweep > 1 ? getenv("BUSTER_TIER1_SWEEP_TRACE") : NULL;
        if (trace != NULL && trace[0] == '3' && sweep != BUSTER_CHECK_TIER1_SWEEP_OUTCOMES)
        {
            // =3: the refusals too, each with the node that refused it.
            fprintf(stderr, "tier1-sweep-refused\tbody=%u\treason=%s\tnode=%u\top=%s\ttype=%s\trule=%u\n", lane->emitting_body, tier1_sweep_refusal_names[sweep - 1], node,
                    node < ir->instruction_count ? ir_op_names[ir->op[node]] : "none", node < ir->instruction_count ? ir_type_names[ir->type[node]] : "none",
                    node < ir->instruction_count && plan.covered[node] == 0 ? (uint32_t)plan.patterns[node].rule : 0u);
        }
        else if (trace != NULL && sweep == BUSTER_CHECK_TIER1_SWEEP_OUTCOMES)
        {
            fprintf(stderr, "tier1-sweep-failed\tbody=%u\terror=%u\tline=%u\tnode=%u\top=%s\n", lane->emitting_body, (uint32_t)error, swept.line, node, node < ir->instruction_count ? ir_op_names[ir->op[node]] : "none");
            if (trace[0] == '2')
            {
                ir_print(ir, scratch, stderr);
            }
        }
        if (error != TIER1_EMIT_OK)
        {
            node = BUSTER_IR_NONE;
            error = tier1_emit_function_cfg(&plan, &analysis.cfg, &options, lane->allowed, &lane->steps[1], scratch, &emitted, &node);
        }
        bool forced_nested = false;
        if (error == TIER1_EMIT_OK && fault != NULL && fault->stage == CHECK_TIER1_EMISSION && fault->cause != CHECK_TIER1_CAUSE_EMISSION)
        {
            // The regression control's nested cause: replace the successful handoff with the raw diagnostic and its
            // wrapper, as a real nested liveness/IR/allocation/CFG/frame failure would leave them.
            diagnostic.cause = check_tier1_fault_emission_cause(fault->cause);
            diagnostic.error = fault->error;
            error = TIER1_EMIT_MEMORY;
            forced_nested = true;
        }
        const bool nested = error != TIER1_EMIT_OK && diagnostic.cause != TIER1_EMIT_CAUSE_NONE;
        outcome = check_tier1_step(CHECK_TIER1_EMISSION, nested ? check_tier1_emission_causes[diagnostic.cause] : CHECK_TIER1_CAUSE_EMISSION,
                                   nested ? diagnostic.error : (uint32_t)error, node, 0, fault);
        if (forced_nested)
        {
            outcome.instruction = fault->instruction;
            outcome.detail = fault->detail;
        }
        outcome.emission_error = error != TIER1_EMIT_OK ? (uint32_t)error : outcome.cause == CHECK_TIER1_CAUSE_EMISSION ? outcome.error : 0;
        outcome.operation = node < ir->instruction_count ? ir->op[node] : IR_OP_COUNT;
        stage = outcome.stage;
    }
    check_tier1_work_enter(&lane->working, CHECK_TIER1_WORK_PUBLISH);
    // The code in `output`, as Tier 0's is: its records, branch columns and references.
    const uint64_t mark = output->length;
    const Tier1SelectCode* selected = &emitted.code;
    X86Instruction* records = stage == CHECK_TIER1_COMPILED ? BUSTER_ARENA_PUSH_ARRAY(output, X86Instruction, (uint64_t)selected->count + 1) : 0;
    uint32_t* branches = stage == CHECK_TIER1_COMPILED ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, (uint64_t)selected->branch_count + 1) : 0;
    uint32_t* targets = stage == CHECK_TIER1_COMPILED ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, (uint64_t)selected->branch_count + 1) : 0;
    LinkReference* references = stage == CHECK_TIER1_COMPILED ? BUSTER_ARENA_PUSH_ARRAY(output, LinkReference, (uint64_t)emitted.reference_count + 1) : 0;
    // Its literals (#2744, EmittedLiteral), which its references name as Tier 1 numbered them (BUSTER_TIER1_EMIT_LITERAL).
    EmittedLiteral* literals = stage == CHECK_TIER1_COMPILED && emitted.literal_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, EmittedLiteral, emitted.literal_count) : 0;
    // Its jump tables of values (#3298, EmittedValueTable), each table's values copied from the pass's arena.
    const uint32_t value_table_count = stage == CHECK_TIER1_COMPILED ? passes.tables_converted : 0;
    EmittedValueTable* value_tables = value_table_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, EmittedValueTable, value_table_count) : 0;
    bool values_copied = value_table_count == 0 || value_tables != 0;
    for (uint32_t k = 0, v = 0; values_copied && value_table_count != 0 && k < table_count; k += 1)
    {
        const int32_t* values = passes.table_values[k];
        int32_t* copy = values != NULL ? BUSTER_ARENA_PUSH_ARRAY(output, int32_t, tables[k].count) : NULL;
        values_copied = values == NULL || copy != NULL;
        if (copy != NULL)
        {
            memcpy(copy, values, (uint64_t)tables[k].count * sizeof(int32_t));
            value_tables[v] = (EmittedValueTable){
                .values = copy,
                .table = table_first + k,
            };
            v += 1;
        }
    }
    // Each label's first record, where the emission defines its symbol (#789). The asm bodies' labels follow the C
    // labels, so one contiguous span protects both sets during post-allocation scheduling (#2351).
    const uint64_t label_count = (uint64_t)emitted.label_count + emitted.asm_label_count;
    uint32_t* labels = stage == CHECK_TIER1_COMPILED && label_count <= UINT32_MAX ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, label_count + 1) : 0;
    uint32_t* asm_names = stage == CHECK_TIER1_COMPILED && emitted.asm_label_count != 0 ? BUSTER_ARENA_PUSH_ARRAY(output, uint32_t, emitted.asm_label_count) : 0;
    // Its frame's events (#1056); with -g, source/storage ranges are published only after final record scheduling.
    EmissionFrameEvent* frames = stage == CHECK_TIER1_COMPILED ? BUSTER_ARENA_PUSH_ARRAY(output, EmissionFrameEvent, (uint64_t)emitted.frame_event_count + 1) : 0;
    if (stage == CHECK_TIER1_COMPILED && (records == 0 || branches == 0 || targets == 0 || references == 0 || labels == 0 || frames == 0 ||
                                          (emitted.literal_count != 0 && literals == 0) || (emitted.asm_label_count != 0 && asm_names == 0) || !values_copied))
    {
        arena_pop_to(output, mark);
        outcome = check_tier1_failure(CHECK_TIER1_PUBLICATION, CHECK_TIER1_CAUSE_ARENA, BUSTER_CHECK_TIER1_ARENA_OUTPUT, BUSTER_IR_NONE, 0);
        stage = outcome.stage;
    }
    if (stage == CHECK_TIER1_COMPILED)
    {
        // An empty column's producer may hold no pointer at all: copying nothing from null is still undefined behavior.
        if (selected->count != 0)
        {
            memcpy(records, selected->records, (uint64_t)selected->count * sizeof(X86Instruction));
        }
        if (selected->branch_count != 0)
        {
            memcpy(branches, selected->branches, (uint64_t)selected->branch_count * sizeof(uint32_t));
            memcpy(targets, selected->targets, (uint64_t)selected->branch_count * sizeof(uint32_t));
        }
        if (emitted.reference_count != 0)
        {
            memcpy(references, emitted.references, (uint64_t)emitted.reference_count * sizeof(LinkReference));
        }
        for (uint32_t k = 0; k < emitted.literal_count; k += 1)
        {
            memcpy(literals[k].words, emitted.literals[k].words, sizeof(literals[k].words));
            literals[k].width = emitted.literal_widths[k];
        }
        if (emitted.label_count != 0)
        {
            memcpy(labels, emitted.label_records, (uint64_t)emitted.label_count * sizeof(uint32_t));
        }
        if (emitted.asm_label_count != 0)
        {
            memcpy(labels + emitted.label_count, emitted.asm_label_records, (uint64_t)emitted.asm_label_count * sizeof(uint32_t));
            memcpy(asm_names, emitted.asm_label_names, (uint64_t)emitted.asm_label_count * sizeof(uint32_t));
        }
        *counts = (CheckTier1Counts){
            .records = selected->count,
            .spill_stores = emitted.spill_stores,
            .spill_loads = emitted.spill_loads,
            .call_stores = emitted.call_stores,
            .call_loads = emitted.call_loads,
            .rematerializations = emitted.rematerializations,
            .dropped_definitions = emitted.dropped_definitions,
            .edge_moves = emitted.edge_moves,
            .spill_slots = emitted.allocation.spill_count,
            .frame_bytes = emitted.frame.maximum_stack_bytes,
            .red_zones = emitted.frame.red_zone && emitted.frame.red_zone_bytes != 0,
            .code_certified = emitted.code_checked && emitted.code_reason == TIER1_CERT_EMITTED_OK,
            .code_uncertified = emitted.code_checked && emitted.code_reason != TIER1_CERT_EMITTED_OK,
            .machine_rows = emitted.machine_rows,
            .row_moves = emitted.row_moves,
            .inlined_calls = inlined_calls,
            .schedule_blocks = pre_blocks,
            .schedule_moved = pre_moved,
            .sunk = sunk,
            .folded = passes.optimized.folded,
            .removed_instructions = passes.optimized.removed_instructions,
            .removed_blocks = passes.optimized.removed_blocks,
            .merged_blocks = passes.optimized.merged_blocks,
            .licm_moved = passes.licm_moved,
            .value_tables = value_table_count,
            .sroa_split = sroa_split,
            .gvn_removed = gvn_applied ? gvn_result.removed : passes.gvn_removed,
            .loads_forwarded = passes.optimized.forwarded_loads,
            .unroll_copies = passes.unroll_copies,
            .unroll_reductions = passes.unroll_reductions,
            .unroll_added = passes.unroll_added,
            .sweep = sweep,
        };
        memcpy(counts->unroll_outcomes, passes.unroll_outcomes, sizeof(counts->unroll_outcomes));
        memcpy(counts->vectorize, passes.vectorize, sizeof(counts->vectorize));
        memcpy(counts->store_motion, passes.store_motion, sizeof(counts->store_motion));
        if (emitted.frame_event_count != 0)
        {
            memcpy(frames, emitted.frame_events, (uint64_t)emitted.frame_event_count * sizeof(EmissionFrameEvent));
        }
        uint32_t epilogue = selected->count;
        const bool published = check_tier1_frame(&emitted, selected->count, &epilogue);
        // --tier1-schedule=post (#172): each block's records reordered, within the cuts the code's columns and events
        // make; the body's start and the epilogue's are cuts with or without -g, so that -g doesn't change the code.
        CheckTier1ScheduleResult scheduled = { .verified = true, .ready = true };
        uint32_t* record_order = NULL;
        if (lane->schedule == BUSTER_CHECK_TIER1_SCHEDULE_POST && !emitted.prepared.asm_opaque)
        {
            record_order = sources ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint32_t, (uint64_t)selected->count + 1) : NULL;
            const uint32_t anchors[2] = { emitted.body_record, epilogue };
            const CheckTier1ScheduleCode schedule = {
                .records = records,
                .count = selected->count,
                .branches = branches,
                .targets = targets,
                .branch_count = selected->branch_count,
                .references = references,
                .reference_count = emitted.reference_count,
                .labels = labels,
                .label_count = (uint32_t)label_count,
                .frames = frames,
                .frame_count = emitted.frame_event_count,
                .anchors = anchors,
                .anchor_count = 2,
                .fixed_ranges = emitted.asm_ranges,
                .fixed_range_count = emitted.asm_range_count,
                .record_order = record_order,
            };
            scheduled = sources && record_order == NULL ? (CheckTier1ScheduleResult){ 0 } : check_tier1_schedule_code(scratch, &schedule, certify || sources);
            counts->schedule_blocks = scheduled.blocks;
            counts->schedule_moved = scheduled.moved;
        }
        CheckTier1Debug debug = { 0 };
        const CheckDebugBinding* source_bindings = sources && lane->lowered != NULL && lane->lowered->debug_bindings != NULL ?
                                                   lane->lowered->debug_bindings[lane->emitting_body] : NULL;
        const bool debug_ready = !sources || !published || !scheduled.ready || !scheduled.verified ||
                                 check_tier1_debug(function, ir, &emitted, record_order, epilogue, source_bindings, output, scratch, &debug);
        *code = (EmittedCode){
            .records = records,
            .count = selected->count,
            .branches = branches,
            .targets = targets,
            .branch_count = selected->branch_count,
            .dispatch_after = emitted.dispatch_after != UINT32_MAX && emitted.asm_range_count == 0 ? emitted.dispatch_after : 0,
            .references = references,
            .reference_count = emitted.reference_count,
            .literals = literals,
            .literal_count = emitted.literal_count,
            .value_tables = value_tables,
            .value_table_count = value_table_count,
            .label_records = labels,
            .label_count = emitted.label_count,
            .asm_label_records = emitted.asm_label_count != 0 ? labels + emitted.label_count : 0,
            .asm_label_names = asm_names,
            .asm_label_count = emitted.asm_label_count,
            .local_count = sources ? function->local_count : 0,
            .local_ranges = debug.local_ranges,
            .local_range_count = debug.local_range_count,
            .source_records = debug.source_records,
            .source_origins = debug.source_origins,
            .source_count = debug.source_count,
            .source_inlines = debug.inlines,
            .source_inline_count = debug.inline_count,
            .frames = emitted.frame_event_count != 0 ? frames : 0,
            .frame_count = emitted.frame_event_count,
            .frame_status = EMITTED_FRAME_DESCRIBED,
            .swift_error_return = function->swift_error_parameter != 0,
            // An asm body that moves a value into rsp (#1846) leaves the frame to the program, which the verifier doesn't read.
            .assembly = tier0_asm_stack(function),
        };
        // Its unwind table's shape (#177): open where its code doesn't end in its last return's ret, and the returns
        // whose epilogues' rules are brackets of their own (all of an open frame's, all but the last of a closed one's).
        const bool closed = selected->count != 0 && emitted.exit_count != 0 && emitted.exits[emitted.exit_count - 1] == selected->count - 1;
        const bool framed = emitted.frame_event_count != 0;
        counts->open_frames = framed && !closed;
        counts->return_tails = !framed ? 0 : closed ? emitted.exit_count - 1 : emitted.exit_count;
        outcome = !debug_ready ? check_tier1_failure(CHECK_TIER1_PUBLICATION, CHECK_TIER1_CAUSE_ARENA, BUSTER_CHECK_TIER1_ARENA_OUTPUT, BUSTER_IR_NONE, 0) :
                  !scheduled.ready ? check_tier1_failure(CHECK_TIER1_PUBLICATION, CHECK_TIER1_CAUSE_ARENA, BUSTER_CHECK_TIER1_ARENA_SCHEDULE, BUSTER_IR_NONE, 0) :
                                     check_tier1_step(CHECK_TIER1_PUBLICATION, CHECK_TIER1_CAUSE_PUBLICATION,
                                                      !published            ? BUSTER_CHECK_TIER1_FRAME_PUBLICATION :
                                                      !scheduled.verified ? BUSTER_CHECK_TIER1_SCHEDULE : 0,
                                                      BUSTER_IR_NONE, 0, fault);
        if (outcome.category != CHECK_TIER1_SUCCESS)
        {
            arena_pop_to(output, mark);
            *code = (EmittedCode){ 0 };
            *counts = (CheckTier1Counts){ 0 };
        }
    }
    const bool success = outcome.category == CHECK_TIER1_SUCCESS;
    if (!success)
    {
        arena_pop_to(output, mark);
        *code = (EmittedCode){ 0 };
        *counts = (CheckTier1Counts){ 0 };
    }
    // Only the copies in output may escape this invocation, on success as on a refusal. Invalidate before retiring
    // the optimized columns or graph, so no live capability authorizes recycled storage.
    ir_verified_invalidate(&revision);
    for (uint32_t k = 0; k < BUSTER_CHECK_TIER1_STEPS; k += 1)
    {
        arena_pop_to(&lane->steps[k], 0);
    }
    if (!success)
    {
        arena_pop_to(&lane->scratch, 0);
        if (outcome.stage == CHECK_TIER1_RESOURCE)
        {
            check_tier1_lane_release(lane);
        }
    }
    return outcome;
}

static void check_tier1_print_refusal(FILE* stream, const uint8_t* name, uint32_t length, CheckTier1Outcome outcome)
{
    const char* operation = outcome.stage == CHECK_TIER1_SELECTION && outcome.operation < IR_OP_COUNT ? ir_op_names[outcome.operation] :
                            outcome.stage == CHECK_TIER1_SELECTION && outcome.operation == IR_OP_COUNT ? "function" : "none";
    // A refused call's kinds, comma-separated, past the fields every refusal has (#1116).
    char kinds[256] = { 0 };
    uint32_t used = 0;
    for (uint32_t k = 0; k < CHECK_TIER1_CALL_KIND_COUNT; k += 1)
    {
        const int written = ((outcome.call_kinds >> k) & 1) != 0 ? snprintf(kinds + used, sizeof(kinds) - used, "%s%s", used == 0 ? "\tcall=" : ",", check_tier1_call_kind_names[k]) : 0;
        used += written > 0 && used + (uint32_t)written < sizeof(kinds) ? (uint32_t)written : 0;
    }
    fprintf(stream, "tier1-refused\t%.*s\t%s\tcategory=%s\tcause=%s\terror=%" PRIu32 "\tinstruction=%" PRIu32 "\tdetail=%" PRIu32
                    "\toperation=%s\temission_error=%" PRIu32 "\tdominance_checked=%" PRIu32 "\tfallback=%s%s\n",
            (int)length, (const char*)name, check_tier1_stage_names[outcome.stage], check_tier1_category_names[outcome.category],
            check_tier1_cause_names[outcome.cause], outcome.error, outcome.instruction, outcome.detail, operation, outcome.emission_error,
            (uint32_t)outcome.dominance_checked, outcome.fallback == CHECK_TIER1_FALLBACK_TIER0 ? "tier0" : "forbidden", kinds);
}

// --tier1-function-work's line (#4400): a body's tier, typed entries, optimized instructions, records and its pipeline's
// user instructions by part, with the two halves #4336 replaces; with --tier1-sweeps what the sweeps made of it
// (CheckTier1Counts.sweep, #4410); its name last, as its symbol has it.
static void check_tier1_print_work(FILE* stream, const uint8_t* name, uint32_t length, const char* tier, uint32_t entries, uint32_t records, uint32_t sweep, const CheckTier1Work* work)
{
    uint64_t front = 0;
    uint64_t back = 0;
    fprintf(stream, "tier1-function-work\ttier=%s\tentries=%" PRIu32 "\trows=%" PRIu32 "\trecords=%" PRIu32 "\tcounted=%u", tier, entries, work->rows, records, work->failed != 0 ? 0u : 1u);
    for (uint32_t k = 0; k < CHECK_TIER1_WORK_COUNT; k += 1)
    {
        // A body whose counter failed has no count the totals take.
        const uint64_t part = work->failed != 0 ? 0 : work->instructions[k];
        front += ((BUSTER_CHECK_TIER1_WORK_FRONT >> k) & 1) != 0 ? part : 0;
        back += ((BUSTER_CHECK_TIER1_WORK_BACK >> k) & 1) != 0 ? part : 0;
        fprintf(stream, "\t%s=%" PRIu64, check_tier1_work_names[k], part);
    }
    if (sweep != 0)
    {
        fprintf(stream, "\tsweeps=%s", sweep == BUSTER_CHECK_TIER1_SWEEP_OUTCOMES ? "failed" : sweep - 1 < TIER1_SWEEP_REFUSALS ? tier1_sweep_refusal_names[sweep - 1] : "unknown");
    }
    fprintf(stream, "\tfront=%" PRIu64 "\tback=%" PRIu64 "\tname=%.*s\n", front, back, (int)length, name != NULL ? (const char*)name : "");
}

static void check_tier1_print_report(FILE* stream, const CheckTier1Report* report)
{
    const char* const* stages = check_tier1_stage_names;
    fprintf(stream, "tier1\tfunctions=%" PRIu32, report->functions);
    for (uint32_t s = 0; s < CHECK_TIER1_STAGE_COUNT; s += 1)
    {
        fprintf(stream, "\t%s=%" PRIu32, stages[s], report->stages[s]);
    }
    fprintf(stream, "\trequested=%" PRIu32 "\tadmitted=%" PRIu32 "\tcompiled=%" PRIu32 "\tunsupported=%" PRIu32 "\tresource_failures=%" PRIu32
                    "\tresource_retries=0\tinternal_failures=%" PRIu32 "\tfallbacks=%" PRIu32,
            report->requested, report->admitted, report->categories[CHECK_TIER1_SUCCESS], report->categories[CHECK_TIER1_UNSUPPORTED],
            report->categories[CHECK_TIER1_RESOURCE_FAILURE], report->categories[CHECK_TIER1_INTERNAL], report->fallbacks);
    for (uint32_t k = 0; k < BUSTER_CHECK_TIER1_OPERATIONS; k += 1)
    {
        if (report->operations[k] != 0 && k < IR_OP_COUNT)
        {
            fprintf(stream, "\tselection.%s=%" PRIu32, ir_op_names[k], report->operations[k]);
        }
        else if (report->operations[k] != 0 && k == IR_OP_COUNT)
        {
            fprintf(stream, "\tselection.function=%" PRIu32, report->operations[k]);
        }
        else if (report->operations[k] != 0)
        {
            fprintf(stream, "\tselection.error%" PRIu32 "=%" PRIu32, k - IR_OP_COUNT, report->operations[k]);
        }
    }
    for (uint32_t k = 0; k < CHECK_TIER1_CALL_KIND_COUNT; k += 1)
    {
        if (report->calls[k] != 0)
        {
            fprintf(stream, "\tselection.call.%s=%" PRIu32, check_tier1_call_kind_names[k], report->calls[k]);
        }
    }
    for (uint32_t k = 0; k < BUSTER_CHECK_TIER1_OPERATIONS; k += 1)
    {
        if (report->emission[k] != 0)
        {
            fprintf(stream, "\temission.error%" PRIu32 "=%" PRIu32, k, report->emission[k]);
        }
    }
    fprintf(stream, "\trecords=%" PRIu64 "\tspill_stores=%" PRIu64 "\tspill_loads=%" PRIu64 "\tcall_stores=%" PRIu64 "\tcall_loads=%" PRIu64 "\trematerializations=%" PRIu64
                    "\tdropped_definitions=%" PRIu64 "\tedge_moves=%" PRIu64 "\tspill_slots=%" PRIu64 "\tframe_bytes=%" PRIu64 "\topen_frames=%" PRIu64
                    "\treturn_tails=%" PRIu64 "\tred_zones=%" PRIu64 "\tcode_certified=%" PRIu64 "\tcode_uncertified=%" PRIu64 "\tmachine_rows=%" PRIu64 "\trow_moves=%" PRIu64 "\tinlined=%" PRIu64
                    "\tschedule_blocks=%" PRIu64 "\tschedule_moved=%" PRIu64 "\tsunk=%" PRIu64 "\tfolded=%" PRIu64 "\tremoved_instructions=%" PRIu64
                    "\tremoved_blocks=%" PRIu64 "\tmerged_blocks=%" PRIu64 "\tlicm_moved=%" PRIu64 "\tsroa_split=%" PRIu64 "\tgvn_removed=%" PRIu64 "\tloads_forwarded=%" PRIu64
                    "\tvalue_tables=%" PRIu64 "\tdead=%" PRIu64 "\n",
            report->records, report->spill_stores, report->spill_loads, report->call_stores, report->call_loads, report->rematerializations,
            report->dropped_definitions, report->edge_moves, report->spill_slots, report->frame_bytes, report->open_frames, report->return_tails, report->red_zones,
            report->code_certified, report->code_uncertified, report->machine_rows, report->row_moves, report->inlined_calls, report->schedule_blocks,
            report->schedule_moved, report->sunk, report->folded, report->removed_instructions, report->removed_blocks, report->merged_blocks, report->licm_moved,
            report->sroa_split, report->gvn_removed, report->loads_forwarded, report->value_tables, report->dead_functions);
    // The loop vectorizer's (#2743, on by default), where it examined a loop: a line of its own, so that the line above
    // keeps its fields.
    static const char* const refusals[IR_VECTORIZE_REFUSALS] = { "shape", "induction", "phi", "operation", "address", "use", "dependence", "width" };
    if (report->vectorize[0] != 0)
    {
        fprintf(stream, "tier1-vectorize\tloops=%" PRIu64 "\tvectorized=%" PRIu64 "\tbytes16=%" PRIu64 "\tbytes32=%" PRIu64 "\tbytes64=%" PRIu64 "\treductions=%" PRIu64 "\tguards=%" PRIu64,
                report->vectorize[0], report->vectorize[1], report->vectorize[2], report->vectorize[3], report->vectorize[4], report->vectorize[5], report->vectorize[6]);
        for (uint32_t k = 0; k < IR_VECTORIZE_REFUSALS; k += 1)
        {
            fprintf(stream, "\trefused.%s=%" PRIu64, refusals[k], report->vectorize[7 + k]);
        }
        fprintf(stream, "\n");
    }
    // --tier1-passes=+unroll's loops (#2755), where it saw one: each outcome's count, then the main loops' copies, the
    // reductions they split and the instructions they added.
    uint64_t loops = 0;
    for (uint32_t k = 0; k < IR_UNROLL_OUTCOME_COUNT; k += 1)
    {
        loops += report->unroll_outcomes[k];
    }
    if (loops != 0)
    {
        fprintf(stream, "tier1-unroll\tloops=%" PRIu64, loops);
        for (uint32_t k = 0; k < IR_UNROLL_OUTCOME_COUNT; k += 1)
        {
            fprintf(stream, "\t%s=%" PRIu64, ir_unroll_outcome_names[k], report->unroll_outcomes[k]);
        }
        fprintf(stream, "\tcopies=%" PRIu64 "\treductions=%" PRIu64 "\tadded=%" PRIu64 "\n", report->unroll_copies, report->unroll_reductions, report->unroll_added);
    }
    // Loop store motion's (#3309), where it looked at a loop: the loops that store to a listed symbol by outcome, their
    // stored keys by refusal (`keys` the moved ones), the loads that read a slot, the stores a slot takes too and the
    // instructions added.
    uint64_t motion_loops = 0;
    for (uint32_t k = 0; k < IR_STORE_MOTION_OUTCOME_COUNT; k += 1)
    {
        motion_loops += report->store_motion[k];
    }
    if (motion_loops != 0)
    {
        fprintf(stream, "tier1-store-motion\tloops=%" PRIu64, motion_loops);
        for (uint32_t k = 0; k < IR_STORE_MOTION_OUTCOME_COUNT; k += 1)
        {
            fprintf(stream, "\t%s=%" PRIu64, ir_store_motion_outcome_names[k], report->store_motion[k]);
        }
        fprintf(stream, "\tkeys=%" PRIu64, report->store_motion[IR_STORE_MOTION_OUTCOME_COUNT + IR_STORE_MOTION_KEY_MOVED]);
        for (uint32_t k = 1; k < IR_STORE_MOTION_KEY_COUNT; k += 1)
        {
            fprintf(stream, "\tkey.%s=%" PRIu64, ir_store_motion_key_names[k], report->store_motion[IR_STORE_MOTION_OUTCOME_COUNT + k]);
        }
        const uint32_t tail = IR_STORE_MOTION_OUTCOME_COUNT + IR_STORE_MOTION_KEY_COUNT;
        fprintf(stream, "\tloads=%" PRIu64 "\tstores=%" PRIu64 "\tadded=%" PRIu64, report->store_motion[tail], report->store_motion[tail + 1], report->store_motion[tail + 2]);
        // #3346: the moved keys whose stores sank, those whose stores stayed by why, and the sunk keys' write-backs.
        fprintf(stream, "\tsunk=%" PRIu64, report->store_motion[tail + 3 + IR_STORE_MOTION_SINK_SUNK]);
        for (uint32_t k = 1; k < IR_STORE_MOTION_SINK_COUNT; k += 1)
        {
            fprintf(stream, "\tsink.%s=%" PRIu64, ir_store_motion_sink_names[k], report->store_motion[tail + 3 + k]);
        }
        fprintf(stream, "\twrite-backs=%" PRIu64 "\n", report->store_motion[tail + 3 + IR_STORE_MOTION_SINK_COUNT]);
    }
    // --tier1-sweeps' (#4410), where the sweeps were given a body: those they compiled, those they refused by reason and
    // those they failed on, which the CFG consumer compiled.
    uint64_t swept = 0;
    for (uint32_t k = 0; k < BUSTER_CHECK_TIER1_SWEEP_OUTCOMES; k += 1)
    {
        swept += report->sweeps[k];
    }
    if (swept != 0)
    {
        fprintf(stream, "tier1-sweeps\tfunctions=%" PRIu64 "\ttaken=%" PRIu64, swept, report->sweeps[TIER1_SWEEP_TAKEN]);
        for (uint32_t k = 1; k < TIER1_SWEEP_REFUSALS; k += 1)
        {
            fprintf(stream, "\trefused.%s=%" PRIu64, tier1_sweep_refusal_names[k], report->sweeps[k]);
        }
        fprintf(stream, "\tfailed=%" PRIu64 "\n", report->sweeps[BUSTER_CHECK_TIER1_SWEEP_OUTCOMES - 1]);
    }
    // --tier1-work's (#4400): the pipeline's user instructions by part over the bodies it was given, and the two halves
    // #4336 replaces. `uncounted` bodies' counter could not be opened or read (perf_event_open refused): their parts are 0.
    if (report->work_functions != 0)
    {
        uint64_t front = 0;
        uint64_t back = 0;
        fprintf(stream, "tier1-work\tfunctions=%" PRIu64 "\tuncounted=%" PRIu64, report->work_functions, report->work_failed);
        for (uint32_t k = 0; k < CHECK_TIER1_WORK_COUNT; k += 1)
        {
            front += ((BUSTER_CHECK_TIER1_WORK_FRONT >> k) & 1) != 0 ? report->work[k] : 0;
            back += ((BUSTER_CHECK_TIER1_WORK_BACK >> k) & 1) != 0 ? report->work[k] : 0;
            fprintf(stream, "\t%s=%" PRIu64, check_tier1_work_names[k], report->work[k]);
        }
        fprintf(stream, "\tfront=%" PRIu64 "\tback=%" PRIu64 "\n", front, back);
    }
}
