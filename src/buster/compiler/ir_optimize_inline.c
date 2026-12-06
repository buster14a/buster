// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Bounded translation-unit inlining for #139. Include after ir_optimize.c. The caller publishes the shared IR bodies
// and explicit linkage/variadic/noinline facts in one symbol-sorted table. Original code; the graph reference is
// Tarjan, Depth-First Search and Linear Graph Algorithms (1972). The DFS uses explicit bounded stacks, not recursion.
//
// Tarjan components are processed in callee-before-caller order. Recursive members are never candidates. A candidate
// is a leaf whose blocks are one straight line (one block, or #1282's chain, each block's br to the next dropped); its
// operations, faulting accesses and volatile flags are copied in their original order. Parameters become the already
// evaluated actual arguments; the final return becomes COPY or disappears for void. A previously rewritten acyclic
// function may become a leaf, allowing nested expansion. Such an expansion leaves the caller's blocks and predecessor
// identities as they were. Every variable side-table slice is rebuilt per occurrence, because valid source slices can
// overlap with different roles.
//
// #2541's general splice (IrInlineOptions.control_flow) takes a callee of any other control flow: blocks, phis, branches,
// switches, several returns or none, and calls of its own of any kind, but labels, a variadic frame and the dynamic
// stack's operations. The call's block ends there in a br to the callee's entry, the callee's blocks follow it with their
// values, blocks and side-table rows rebased and each ret a br to a new continuation block, which begins with the result (a
// phi of the returned values, a COPY of the one, or an undef) and goes on with the rest of the caller's block. A caller
// block's branches in go to its first part and its edges out leave its last, which its successors' phis name. The
// callee's slots without lifetime markers, and the aggregate arguments' copies, are bracketed by a start in the head and an
// end in the continuation, after the result's copy. Its calls keep their ABI records, appended to the caller's. The callee's
// operand columns are rebased 16 nodes a vector by kind tables looked up by opcode (ir_inline_splice), wherever its
// parameters are and however many (#3449).
//
// #1282 takes SIMD functions, the x86 intrinsic wrappers': a callee's vectors, masks and machine rows are copied with it
// (its vector constants and rows appended to the caller's, IR_VCONST's index and IrCall.row rebased, a row call staying a
// call), and so are its asm bodies (#1839: appended, IrCall.body rebased, a body call staying a call whose block argument
// is the callee's slot's rebased address), and its stack slots (IR_STACK_ADDR's and IR_LIFETIME's rebased). A call that passes or returns aggregates
// by value (#131's ABI records) is inlined where its records are the callee's own: each aggregate argument's bytes are
// copied into a fresh slot of the caller, whose address the callee's parameter becomes (the callee owns its copy, as the
// convention's callee does), and an aggregate result's bytes from the address the callee returns into the call's
// destination. A copy is one vector load and store where the aggregate is in a vector register whole and the options
// allow its width (IrInlineOptions.vector_copies), else 8-, 4-, 2- and 1-byte integers. SROA and promotion then make the
// copies values (ir_optimize_sroa.c's `flagged`).
//
// Costs are structural units: cloned instructions plus copied constant/address rows, not measured cycles or bytes.
// Per-call cost columns receive one masked 16-lane threshold sweep. Caller/unit growth
// admission and graph walks are deterministic scalar protocols. No profitable threshold is claimed without target
// measurement. Disabled mode still validates and clones the unit, retaining every original call.
//
// Inputs are immutable, unpadded and borrowed. They may precede the output arena's unused tail; scratch is disjoint.
// The result owns fresh function and audit columns in output. Failure preserves it and both arena lengths; successful
// calls restore scratch. Rebuild CFG/use analyses after this pass. Full corpus/native performance acceptance is pending.

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "host_isa.h"

#define BUSTER_IR_INLINE_INTERNAL 1u
#define BUSTER_IR_INLINE_NOINLINE 2u
#define BUSTER_IR_INLINE_VARIADIC 4u
#define BUSTER_IR_INLINE_FLAGS 7u
#define BUSTER_IR_INLINE_MAX_FUNCTIONS (1u << 16)
#define BUSTER_IR_INLINE_MAX_ITEMS (1u << 20)
#define BUSTER_IR_INLINE_MAX_TOTAL (1u << 22)
// IrInlineOptions.add_sites's default: on the 9700X the masked adds over every site take fewer cycles than the gathers'
// flat 5.3 to 7.3 a node at every caller size measured up to 8 sites, and not at 12 (#2541 step 3's record,
// splice_rule_bench.c's `all` form).
#define BUSTER_IR_INLINE_ADD_SITES 8u

typedef struct IrInlineUnit IrInlineUnit;
struct IrInlineUnit
{
    const IrFunction* functions;
    const uint32_t* symbols;
    const uint8_t* flags;
    uint32_t count;
    uint32_t symbol_count;
    // Each function's cost limit as a callee (#2541's classes), or null for IrInlineOptions.maximum_cost for all.
    const uint32_t* limits;
    // 1 + the index of the only function rewritten, or 0 for all (#2541's summaries): the others are callees as they
    // are, finished bodies the caller copies, neither verified again nor rewritten.
    uint32_t only;
};

typedef struct IrInlineOptions IrInlineOptions;
struct IrInlineOptions
{
    uint32_t maximum_cost;
    uint32_t maximum_function_growth;
    uint32_t maximum_unit_instructions;
    // The vectors' widths an aggregate's copy may take where a vector register holds it whole (#1282): bit 0 16 bytes,
    // bit 1 32, bit 2 64, which the target's vectors must have (AVX-512F, and VL for 16 and 32). 0 copies by integers.
    uint8_t vector_copies;
    bool enabled;
    // Whether a callee of any control flow is a candidate (#2541): its blocks spliced at the call (ir_inline_expand_general)
    // rather than one straight line of them cloned in place. Off by default, where such a body is IR_INLINE_BODY.
    bool control_flow;
    // Whether the unit's functions are verified IR (a lowering's or an optimizer's output) and the caller verifies the result
    // before anything reads it (#2541's driver: SROA or promotion): neither is verified here, which would make each
    // expansion's function be verified four times over.
    bool trusted;
    // The most expanded sites a caller's own operands move past by masked adds (IrInlineSites, #2541 step 3), the vector
    // path's: a caller with more takes a gather through its destination tables. 0 gathers always.
    uint8_t add_sites;
};

typedef enum IrInlineDecision
{
    IR_INLINE_SELECTED,
    IR_INLINE_DISABLED,
    IR_INLINE_INDIRECT,
    IR_INLINE_UNKNOWN_SYMBOL,
    IR_INLINE_EXTERNAL,
    IR_INLINE_NOINLINE,
    IR_INLINE_VARIADIC,
    IR_INLINE_RECURSIVE,
    IR_INLINE_BODY,
    IR_INLINE_COST,
    IR_INLINE_GROWTH,
    // A call that passes or returns an aggregate by value: its ABI records (#131) stay a call's.
    IR_INLINE_ABI,
    // A direct call whose signature isn't its callee's (#2721): through a declaration of another type, or unprototyped
    // with arguments other than the callee's parameters (ir_inline_signature). Its caller's other calls are still taken.
    IR_INLINE_SIGNATURE,
    IR_INLINE_DECISION_COUNT,
} IrInlineDecision;

typedef struct IrInlineResult IrInlineResult;
struct IrInlineResult
{
    IrFunction* functions;
    uint32_t function_count;
    // CSR of original call sites by input function. Bodies remain in the input function-table order.
    uint32_t* call_offsets;
    uint32_t* call_nodes;
    uint32_t* callees;
    uint32_t* costs;
    uint32_t* expanded_sizes;
    uint8_t* decisions;
    uint32_t call_count;
    uint32_t* components;
    uint8_t* recursive;
    uint32_t component_count;
    uint32_t inlined_calls;
    uint64_t input_instructions;
    uint64_t output_instructions;
    uint64_t retained_bytes;
    uint64_t scratch_bytes;
};

// A callee's shape as a candidate, computed once its body is final (ir_inline_shape). `size` is what an expansion clones of
// it: a straight line's nodes but its parameters and br's, plus its result's COPY; a general body's (#2541) nodes but its
// parameters, the br into it, its result's node and its unmarked slots' lifetime markers, a start and an end each.
typedef struct IrInlineBody IrInlineBody;
struct IrInlineBody
{
    uint32_t size;
    uint32_t cost;
    bool supported;
    // A body of any control flow (IrInlineOptions.control_flow), spliced with its blocks (ir_inline_expand_general).
    bool general;
    uint32_t returns;
    uint32_t parameters;
    // The PARAM nodes that begin its first block, which the splice skips, and one past its last PARAM node: a value below
    // it is a parameter or a node among the parameters, which the splice maps by its table (ir_inline_splice).
    uint32_t prefix;
    uint32_t mapped;
    // Its slots without lifetime markers of their own, which an expansion brackets (`marked`, a byte a slot, says which).
    uint32_t unmarked;
    const uint8_t* marked;
    // The words its rebuilt slices take: phis', switches', calls' arguments and ternary intrinsics' (extra), calls' fixed
    // types and its calls' descriptors.
    uint32_t extra;
    uint32_t types;
    uint32_t descriptors;
};

// What a general expansion (#2541) puts where, past its start: the head (its aggregate arguments' copies, lifetime starts and
// the br into the callee), the callee's body, its result's node at `result` (BUSTER_IR_NONE without one) and the rest.
typedef struct IrInlineLayout IrInlineLayout;
struct IrInlineLayout
{
    uint64_t head;
    uint64_t body;
    uint64_t result;
    uint64_t total;
};

// The splice's operand kinds by opcode (#2541), one table a column (a, b, c), from the IR's operand tables: a value, a
// value where it isn't BUSTER_IR_NONE, a block, or a row of a side table, each rebased by its own base; and the rest kept.
#define BUSTER_IR_INLINE_KEEP 0u
#define BUSTER_IR_INLINE_VALUE 1u
#define BUSTER_IR_INLINE_OPTIONAL 2u
#define BUSTER_IR_INLINE_BLOCK 3u
#define BUSTER_IR_INLINE_CONSTANT 4u
#define BUSTER_IR_INLINE_VECTOR 5u
#define BUSTER_IR_INLINE_SLOT 6u
#define BUSTER_IR_INLINE_ADDRESS 7u
// The operations whose operands the splice rebuilds after their columns: slices of extra and calls' descriptors.
#define BUSTER_IR_INLINE_REBUILT 1u

typedef struct IrInlineKinds IrInlineKinds;
struct IrInlineKinds
{
    uint8_t columns[3][BUSTER_IR_OP_TABLE];
    uint8_t rebuilt[BUSTER_IR_OP_TABLE];
};

// What one expansion adds to its caller past the callee's cloned body (#1282): the aggregate copies' instructions,
// addresses and slots. 64-bit, so that a call's aggregates of up to 4 GiB each sum without wrapping and the bounds refuse
// it.
typedef struct IrInlineCopies IrInlineCopies;
struct IrInlineCopies
{
    uint64_t instructions;
    uint64_t addresses;
    uint64_t slots;
};

static __attribute__((unused)) IrInlineOptions ir_inline_options(void)
{
    const IrInlineOptions options = {
        .maximum_cost = 32,
        .maximum_function_growth = 256,
        .maximum_unit_instructions = BUSTER_IR_INLINE_MAX_TOTAL,
        .enabled = true,
        .add_sites = BUSTER_IR_INLINE_ADD_SITES,
    };
    return options;
}

static bool ir_inline_overlap(const void* first, uint64_t first_bytes, const void* second, uint64_t second_bytes)
{
    const uintptr_t a = (uintptr_t)first;
    const uintptr_t b = (uintptr_t)second;
    return first_bytes != 0 && second_bytes != 0 && (a <= b ? b - a < first_bytes : a - b < second_bytes);
}

static bool ir_inline_tail_conflict(const void* pointer, uint64_t bytes, const Arena* output, const Arena* scratch)
{
    return ir_inline_overlap(pointer, bytes, output->base + output->length, output->capacity - output->length) || ir_inline_overlap(pointer, bytes, scratch->base, scratch->capacity);
}

static bool ir_inline_function_conflict(const IrFunction* function, const Arena* output, const Arena* scratch)
{
    const void* pointers[] = {
        function,
        function->op,
        function->type,
        function->flags,
        function->alignment_log2,
        function->a,
        function->b,
        function->c,
        function->block_offsets,
        function->extra,
        function->constants,
        function->vector_constants,
        function->rows,
        function->asm_bodies,
        function->slots,
        function->addresses,
        function->calls,
        function->call_types,
        function->parameter_types,
        function->labels,
        function->abi_calls,
        function->passed,
        function->debug,
        function->debug != NULL ? function->debug->origins : NULL,
        function->debug != NULL ? function->debug->locals : NULL,
        function->debug != NULL ? function->debug->scalars : NULL,
        function->debug != NULL ? function->debug->bindings : NULL,
        function->debug != NULL ? function->debug->regions : NULL,
        function->debug != NULL ? function->debug->binding_flags : NULL,
    };
    const uint64_t counts[] = {
        sizeof(*function),
        function->instruction_count,
        function->instruction_count,
        function->instruction_count,
        function->instruction_count,
        (uint64_t)function->instruction_count * 4,
        (uint64_t)function->instruction_count * 4,
        (uint64_t)function->instruction_count * 4,
        ((uint64_t)function->block_count + 1) * 4,
        (uint64_t)function->extra_count * 4,
        (uint64_t)function->constant_count * sizeof(IrConstant),
        (uint64_t)function->vector_constant_count * sizeof(IrSimdValue),
        (uint64_t)function->row_count * sizeof(Tier0Operation),
        (uint64_t)function->asm_body_count * sizeof(IrAsmBody),
        (uint64_t)function->slot_count * sizeof(IrSlot),
        (uint64_t)function->address_count * sizeof(IrAddress),
        (uint64_t)function->call_count * sizeof(IrCall),
        function->call_type_count,
        function->parameter_count,
        (uint64_t)function->label_count * 4,
        (uint64_t)function->abi_call_count * sizeof(IrAbiCall),
        (uint64_t)function->passed_count * sizeof(IrPassed),
        function->debug != NULL ? sizeof(IrDebugInfo) : 0,
        function->debug != NULL ? (uint64_t)function->instruction_count * sizeof(uint32_t) : 0,
        function->debug != NULL ? (uint64_t)function->slot_count * sizeof(uint32_t) : 0,
        function->debug != NULL ? (uint64_t)function->debug->scalar_count * sizeof(IrDebugScalar) : 0,
        function->debug != NULL ? (uint64_t)function->debug->binding_count * sizeof(IrDebugBinding) : 0,
        function->debug != NULL ? (uint64_t)function->debug->region_count * sizeof(IrDebugRegion) : 0,
        function->debug != NULL && function->debug->binding_flags != NULL ? function->debug->local_count : 0,
    };
    bool conflict = false;
    for (uint32_t i = 0; !conflict && i < sizeof(pointers) / sizeof(pointers[0]); i += 1)
    {
        conflict = ir_inline_tail_conflict(pointers[i], counts[i], output, scratch);
    }
    return conflict;
}

static bool ir_inline_sizes_valid(const IrFunction* function)
{
    return function->instruction_count <= BUSTER_IR_INLINE_MAX_ITEMS && function->block_count <= BUSTER_IR_INLINE_MAX_ITEMS && function->extra_count <= BUSTER_IR_INLINE_MAX_ITEMS && function->constant_count <= BUSTER_IR_INLINE_MAX_ITEMS && function->vector_constant_count <= BUSTER_IR_INLINE_MAX_ITEMS && function->slot_count <= BUSTER_IR_INLINE_MAX_ITEMS && function->address_count <= BUSTER_IR_INLINE_MAX_ITEMS && function->call_count <= BUSTER_IR_INLINE_MAX_ITEMS && function->call_type_count <= BUSTER_IR_INLINE_MAX_ITEMS && function->parameter_count <= BUSTER_IR_INLINE_MAX_ITEMS && function->row_count <= BUSTER_IR_INLINE_MAX_ITEMS &&
           function->asm_body_count <= BUSTER_IR_INLINE_MAX_ITEMS && function->passed_count <= BUSTER_IR_INLINE_MAX_ITEMS && function->abi_call_count <= BUSTER_IR_INLINE_MAX_ITEMS;
}

static uint32_t ir_inline_symbol(const IrInlineUnit* unit, uint32_t symbol)
{
    uint32_t first = 0;
    uint32_t end = unit->count;
    while (first < end)
    {
        const uint32_t middle = first + (end - first) / 2;
        if (unit->symbols[middle] < symbol)
        {
            first = middle + 1;
        }
        else
        {
            end = middle;
        }
    }
    return first < unit->count && unit->symbols[first] == symbol ? first : BUSTER_IR_NONE;
}

// Count the direct and indirect call sites, or write their source nodes and unit callees in that same order.
// Row and asm calls have no callee. Only a lane holding IR_CALL needs its descriptor checked.
static uint32_t ir_inline_sites(const IrInlineUnit* unit, const IrFunction* function, uint32_t* nodes, uint32_t* callees)
{
    uint32_t count = 0;
    for (uint32_t first = 0; function->call_count != 0 && first < function->instruction_count;)
    {
        const uint32_t left = function->instruction_count - first;
        const uint32_t length = left < 64 ? left : 64;
        const __mmask64 lanes = length == 64 ? ~(__mmask64)0 : (((__mmask64)1 << length) - 1);
        const __m512i ops = _mm512_maskz_loadu_epi8(lanes, function->op + first);
        const __mmask64 direct = _mm512_mask_cmpeq_epi8_mask(lanes, ops, _mm512_set1_epi8(IR_CALL));
        uint64_t sites = direct | _mm512_mask_cmpeq_epi8_mask(lanes, ops, _mm512_set1_epi8(IR_CALL_INDIRECT));
        for (; sites != 0; sites &= sites - 1)
        {
            const uint32_t lane = (uint32_t)__builtin_ctzll(sites);
            const uint32_t node = first + lane;
            const bool named = ((direct >> lane) & 1) != 0;
            const IrCall* call = named ? &function->calls[function->b[node]] : NULL;
            if (call == NULL || (call->row == 0 && call->body == 0))
            {
                if (nodes != NULL)
                {
                    nodes[count] = node;
                    callees[count] = named ? ir_inline_symbol(unit, function->a[node]) : BUSTER_IR_NONE;
                }
                count += 1;
            }
        }
        first += length;
    }
    return count;
}

// Whether a direct call is its callee's to expand by signature (#2721): of the callee's variadic status, result type and
// parameters, count and types; otherwise it stays a call (IR_INLINE_SIGNATURE), its caller's other calls still taken. An
// unprototyped call is variadic and its callee isn't: it is the callee's where its arguments are exactly the callee's
// parameters, as with a prototype, and has no ABI records. A call with ABI records (#131) has the convention's shape,
// which only its records give (a hidden pointer its callee takes as parameter 0, a void call of a callee whose result is
// the address of its bytes): its result and parameters' IR types aren't its callee's, though whether it is variadic is,
// and its records decide (IR_INLINE_ABI). A variadic callee's calls stay calls by its flag (IR_INLINE_VARIADIC).
static bool ir_inline_signature(const IrFunction* caller, uint32_t node, const IrFunction* callee, uint8_t flags)
{
    const IrCall call = caller->calls[caller->b[node]];
    const bool variadic = (flags & BUSTER_IR_INLINE_VARIADIC) != 0;
    const bool unprototyped = call.variadic && !variadic && call.abi == 0 && call.argument_count == call.parameter_count;
    bool match = (call.variadic == variadic || unprototyped) && (call.abi != 0 || (call.result_type == callee->result_type && call.parameter_count == callee->parameter_count));
    for (uint32_t p = 0; match && call.abi == 0 && p < call.parameter_count; p += 1)
    {
        match = caller->call_types[call.type_first + p] == callee->parameter_types[p];
    }
    return match;
}

static IrCheck ir_inline_inputs(const IrInlineUnit* unit, Arena* output, Arena* scratch, IrInlineOptions options, IrInlineResult* result, uint32_t* failed_function)
{
    IrCheck check = ir_check(IR_OK, BUSTER_IR_NONE, 0);
    if (unit->count > BUSTER_IR_INLINE_MAX_FUNCTIONS || options.maximum_unit_instructions > BUSTER_IR_INLINE_MAX_TOTAL || options.maximum_function_growth > BUSTER_IR_INLINE_MAX_ITEMS)
    {
        check.error = IR_ERROR_LIMIT;
    }
    else if ((unit->count != 0 && (!unit->functions || !unit->symbols || !unit->flags)) || (unit->count != 0 && unit->symbol_count < 2) || unit->only > unit->count)
    {
        check.error = IR_ERROR_STRUCTURE;
    }
    else if (unit->limits != 0 && ir_inline_tail_conflict(unit->limits, (uint64_t)unit->count * 4, output, scratch))
    {
        check.error = IR_ERROR_STRUCTURE;
    }
    else if (ir_inline_tail_conflict(unit, sizeof(*unit), output, scratch) || ir_inline_tail_conflict(unit->functions, (uint64_t)unit->count * sizeof(IrFunction), output, scratch) || ir_inline_tail_conflict(unit->symbols, (uint64_t)unit->count * 4, output, scratch) || ir_inline_tail_conflict(unit->flags, unit->count, output, scratch))
    {
        check.error = IR_ERROR_STRUCTURE;
    }
    bool ok = true;
    // Check every borrowed span against the entry tail before making any output allocation. Moving the tail first
    // could conceal an alias with an audit column allocated immediately below the new tail.
    for (uint32_t f = 0; check.error == IR_OK && f < unit->count; f += 1)
    {
        *failed_function = f;
        if (!ir_inline_sizes_valid(&unit->functions[f]))
        {
            check.error = IR_ERROR_LIMIT;
        }
        else if (ir_inline_function_conflict(&unit->functions[f], output, scratch))
        {
            check.error = IR_ERROR_STRUCTURE;
        }
    }
    if (check.error == IR_OK)
    {
        result->call_offsets = ir_allocate(output, (uint64_t)unit->count + 1, 4, &ok);
        if (!ok)
        {
            check.error = IR_ERROR_MEMORY;
        }
    }
    for (uint32_t f = 0; check.error == IR_OK && f < unit->count; f += 1)
    {
        *failed_function = f;
        const IrFunction* function = &unit->functions[f];
        if (!ir_inline_sizes_valid(function))
        {
            check.error = IR_ERROR_LIMIT;
        }
        else if (unit->symbols[f] == 0 || unit->symbols[f] >= unit->symbol_count || (f != 0 && unit->symbols[f - 1] >= unit->symbols[f]) || (unit->flags[f] & ~BUSTER_IR_INLINE_FLAGS) != 0 || function->symbol_count != unit->symbol_count)
        {
            check.error = IR_ERROR_METADATA;
        }
        else if (!options.trusted && (unit->only == 0 || unit->only - 1 == f))
        {
            const uint64_t mark = scratch->length;
            IrOptimizeWork work = { 0 };
            check = ir_optimize_prepare(&work, function, output, scratch, true);
            const uint64_t bytes = scratch->length - mark;
            result->scratch_bytes = bytes > result->scratch_bytes ? bytes : result->scratch_bytes;
            arena_pop_to(scratch, mark);
        }
        if (check.error == IR_OK)
        {
            result->input_instructions += function->instruction_count;
            if (result->input_instructions > options.maximum_unit_instructions)
            {
                check.error = IR_ERROR_LIMIT;
            }
            result->call_offsets[f] = result->call_count;
            result->call_count += ir_inline_sites(unit, function, NULL, NULL);
        }
    }
    if (check.error == IR_OK)
    {
        result->call_offsets[unit->count] = result->call_count;
        result->functions = ir_allocate(output, unit->count, sizeof(IrFunction), &ok);
        result->call_nodes = ir_allocate(output, result->call_count, 4, &ok);
        result->callees = ir_allocate(output, result->call_count, 4, &ok);
        result->costs = ir_allocate(output, result->call_count, 4, &ok);
        result->expanded_sizes = ir_allocate(output, result->call_count, 4, &ok);
        result->decisions = ir_allocate(output, result->call_count, 1, &ok);
        result->components = ir_allocate(output, unit->count, 4, &ok);
        result->recursive = ir_allocate(output, unit->count, 1, &ok);
        result->function_count = unit->count;
        if (!ok)
        {
            check.error = IR_ERROR_MEMORY;
        }
    }
    // The sites and their callees. A call's signature against its callee's is its decision (ir_inline_choose, #2721), once
    // every body is verified, not the unit's error.
    for (uint32_t f = 0; check.error == IR_OK && f < unit->count; f += 1)
    {
        const IrFunction* function = &unit->functions[f];
        const uint32_t first = result->call_offsets[f];
        if (first < result->call_offsets[f + 1])
        {
            ir_inline_sites(unit, function, result->call_nodes + first, result->callees + first);
        }
    }
    return check;
}

// Iterative Tarjan. Component numbers are sink-first, so a nonrecursive callee has already been rewritten when a
// caller's component is processed. Duplicate edges are harmless; unknown/indirect calls have no graph target.
static IrError ir_inline_components(const IrInlineUnit* unit, Arena* scratch, IrInlineResult* result, uint32_t** order)
{
    const uint32_t count = unit->count;
    bool ok = true;
    uint32_t* indices = ir_allocate(scratch, count, 4, &ok);
    uint32_t* low = ir_allocate(scratch, count, 4, &ok);
    uint32_t* next = ir_allocate(scratch, count, 4, &ok);
    uint32_t* dfs = ir_allocate(scratch, count, 4, &ok);
    uint32_t* active = ir_allocate(scratch, count, 4, &ok);
    uint8_t* stacked = ir_allocate(scratch, count, 1, &ok);
    uint32_t* sizes = ir_allocate(scratch, count, 4, &ok);
    uint32_t* offsets = ir_allocate(scratch, (uint64_t)count + 1, 4, &ok);
    uint32_t* members = ir_allocate(scratch, count, 4, &ok);
    IrError error = ok ? IR_OK : IR_ERROR_MEMORY;
    if (ok)
    {
        for (uint32_t f = 0; f < count; f += 1)
        {
            indices[f] = BUSTER_IR_NONE;
        }
        uint32_t clock = 0;
        uint32_t active_count = 0;
        for (uint32_t root = 0; root < count; root += 1)
        {
            if (indices[root] == BUSTER_IR_NONE)
            {
                uint32_t depth = 1;
                dfs[0] = root;
                indices[root] = clock;
                low[root] = clock++;
                next[root] = result->call_offsets[root];
                active[active_count++] = root;
                stacked[root] = 1;
                while (depth != 0)
                {
                    const uint32_t function = dfs[depth - 1];
                    if (next[function] < result->call_offsets[function + 1])
                    {
                        const uint32_t callee = result->callees[next[function]++];
                        if (callee != BUSTER_IR_NONE)
                        {
                            result->recursive[function] |= callee == function;
                            if (indices[callee] == BUSTER_IR_NONE)
                            {
                                dfs[depth++] = callee;
                                indices[callee] = clock;
                                low[callee] = clock++;
                                next[callee] = result->call_offsets[callee];
                                active[active_count++] = callee;
                                stacked[callee] = 1;
                            }
                            else if (stacked[callee] && indices[callee] < low[function])
                            {
                                low[function] = indices[callee];
                            }
                        }
                    }
                    else
                    {
                        if (low[function] == indices[function])
                        {
                            uint32_t member;
                            do
                            {
                                member = active[--active_count];
                                stacked[member] = 0;
                                result->components[member] = result->component_count;
                                sizes[result->component_count] += 1;
                            } while (member != function);
                            result->component_count += 1;
                        }
                        depth -= 1;
                        if (depth != 0 && low[function] < low[dfs[depth - 1]])
                        {
                            low[dfs[depth - 1]] = low[function];
                        }
                    }
                }
            }
        }
        for (uint32_t f = 0; f < count; f += 1)
        {
            const uint32_t component = result->components[f];
            result->recursive[f] |= sizes[component] > 1;
            offsets[component + 1] += 1;
        }
        for (uint32_t component = 0; component < result->component_count; component += 1)
        {
            offsets[component + 1] += offsets[component];
            next[component] = offsets[component];
        }
        for (uint32_t f = 0; f < count; f += 1)
        {
            members[next[result->components[f]]++] = f;
        }
        *order = members;
    }
    return error;
}

// Whether `op` may be cloned into a caller in its order (#1282 adds the SIMD operations, slots' addresses and lifetimes,
// fences, intrinsics and atomic read/modify/writes): not a terminator before the return, a phi, a call (but a row call,
// which ir_inline_shape checks) or the dynamic stack's operations.
static bool ir_inline_cloned(uint32_t op)
{
    return op != IR_CALL_INDIRECT && op != IR_PHI && op != IR_BR && op != IR_CBR && op != IR_SWITCH && op != IR_RET && op != IR_UNREACHABLE && op != IR_ALLOCA &&
           op != IR_STACK_SAVE && op != IR_STACK_RESTORE && op != IR_BR_INDIRECT && op < IR_OP_COUNT;
}

// Whether the function's blocks are one straight line (#1282): each but the last ends in a br to the next, the last in its
// return, and no other instruction ends a block. The lowering's preheader stays a block of its own past the optimizer's
// CFG cleanup, so a wrapper is two such blocks; its br's are dropped as its body is cloned.
static bool ir_inline_chain(const IrFunction* function)
{
    bool chain = function->block_count != 0 && function->instruction_count != 0 && function->op[function->instruction_count - 1] == IR_RET;
    for (uint32_t block = 0; chain && block + 1 < function->block_count; block += 1)
    {
        const uint32_t end = function->block_offsets[block + 1];
        chain = end > function->block_offsets[block] && function->op[end - 1] == IR_BR && function->a[end - 1] == block + 1;
    }
    return chain;
}

// Whether `op` may be in a general body (#2541): what a straight line clones, an indirect call, a phi and every terminator
// but an indirect branch (its labels would be defined twice); not the dynamic stack's operations, whose frame is the callee's.
static bool ir_inline_general_op(uint32_t op)
{
    return ir_inline_cloned(op) || op == IR_CALL_INDIRECT || op == IR_PHI || op == IR_BR || op == IR_CBR || op == IR_SWITCH || op == IR_RET || op == IR_UNREACHABLE;
}

// Whether a general body's expansion has a result node: a phi, a COPY or an undef of its value; of an aggregate result's
// address (a ptr) but where the callee returns once, whose returned address the copy reads itself.
static bool ir_inline_result_node(const IrFunction* callee, uint32_t returns)
{
    return callee->result_size != 0 ? returns != 1 : callee->result_type != IR_VOID;
}

// The general shape of `function` (#2541) into *body, where it is one: blocks, phis, branches, switches, returns (several or
// none) and calls of its own of any kind. Its lifetime marks go in `scratch` and stay for the unit; false where it has no
// room for them.
static bool ir_inline_general(const IrFunction* function, Arena* scratch, IrInlineBody* body)
{
    bool general = function->block_count != 0 && function->instruction_count != 0;
    uint64_t extra = 0;
    uint64_t types = 0;
    uint32_t descriptors = 0;
    uint32_t returns = 0;
    uint32_t parameters = 0;
    uint32_t prefix = 0;
    uint32_t mapped = 0;
    for (uint32_t node = 0; general && node < function->instruction_count; node += 1)
    {
        const uint32_t op = function->op[node];
        general = ir_inline_general_op(op);
        parameters += op == IR_PARAM;
        prefix += op == IR_PARAM && prefix == node;
        mapped = op == IR_PARAM ? node + 1 : mapped;
        returns += op == IR_RET;
        if (op == IR_CALL || op == IR_CALL_INDIRECT)
        {
            const IrCall descriptor = function->calls[function->b[node]];
            extra += descriptor.argument_count;
            types += descriptor.parameter_count;
            descriptors += 1;
        }
        else if (op == IR_PHI)
        {
            extra += (uint64_t)function->b[node] * 2;
        }
        else if (op == IR_SWITCH)
        {
            extra += (uint64_t)function->c[node] * 2 + 1;
        }
        else if (ir_extra_value_count(function, node) != 0)
        {
            extra += ir_extra_value_count(function, node);
        }
    }
    bool ok = true;
    uint8_t* marked = general && function->slot_count != 0 ? ir_allocate(scratch, function->slot_count, 1, &ok) : 0;
    uint32_t unmarked = 0;
    if (marked != 0)
    {
        memset(marked, 0, function->slot_count);
        for (uint32_t node = 0; node < function->instruction_count; node += 1)
        {
            if (function->op[node] == IR_LIFETIME)
            {
                marked[function->a[node]] = 1;
            }
        }
        for (uint32_t slot = 0; slot < function->slot_count; slot += 1)
        {
            unmarked += marked[slot] == 0;
        }
    }
    const bool result = ir_inline_result_node(function, returns);
    extra += result && returns >= 2 ? (uint64_t)returns * 2 : 0;
    // The br into it, its nodes but its parameters (a ret becomes a br), its result's node, and a start and an end of each
    // unmarked slot's lifetime.
    const uint64_t size = 1 + (uint64_t)function->instruction_count - parameters + result + (uint64_t)unmarked * 2;
    if (ok && general && size < BUSTER_IR_INLINE_MAX_ITEMS && extra < BUSTER_IR_INLINE_MAX_ITEMS && types < BUSTER_IR_INLINE_MAX_ITEMS)
    {
        const uint64_t cost = size + function->constant_count + function->address_count + function->vector_constant_count + function->row_count + function->asm_body_count + function->slot_count;
        *body = (IrInlineBody){
            .size = (uint32_t)size,
            .cost = cost < UINT32_MAX ? (uint32_t)cost : UINT32_MAX - 1,
            .supported = true,
            .general = true,
            .returns = returns,
            .parameters = parameters,
            .prefix = prefix,
            .mapped = mapped,
            .unmarked = unmarked,
            .marked = marked,
            .extra = (uint32_t)extra,
            .types = (uint32_t)types,
            .descriptors = descriptors,
        };
    }
    return ok;
}

// `function`'s shape as a candidate (IrInlineBody), once its body is final: one straight line of blocks (#1282), or with
// `control_flow` any other body the general splice takes (#2541). False where scratch has no room for its marks.
static bool ir_inline_shape(const IrFunction* function, bool control_flow, Arena* scratch, IrInlineBody* shape)
{
    // Labels would be defined twice. A variadic definition's incoming frame is its own, and an aggregate result through a
    // hidden pointer (#131's MEMORY) has the convention's parameters rather than the callee's.
    bool slots = true;
    for (uint32_t slot = 0; slot < function->slot_count; slot += 1)
    {
        slots = slots && (function->slots[slot].flags & (BUSTER_IR_SLOT_REGISTER_SAVE_AREA | BUSTER_IR_SLOT_OVERFLOW_AREA)) == 0;
    }
    bool named = function->label_count != 0;
    for (uint32_t k = 0; !named && k < function->asm_body_count; k += 1)
    {
        named = function->asm_bodies[k].label_count != 0;
    }
    const bool admitted = !named && !function->variadic && slots && (function->parameter_passed == 0 || function->result_abi.kind != BUSTER_ABI_RESULT_MEMORY);
    IrInlineBody body = {
        .cost = UINT32_MAX,
        .supported = ir_inline_chain(function) && admitted,
    };
    bool ok = true;
    if (body.supported)
    {
        // A value's result is a COPY; an aggregate's bytes are copied instead (ir_inline_copies).
        body.size = function->result_type != IR_VOID && function->result_size == 0;
        uint64_t extra = 0;
        uint64_t types = 0;
        uint32_t descriptors = 0;
        for (uint32_t node = 0; node + 1 < function->instruction_count; node += 1)
        {
            // A br is the chain's (ir_inline_chain), between its blocks, and disappears.
            const uint32_t op = function->op[node];
            body.supported &= op == IR_BR || (ir_inline_cloned(op) && (op != IR_CALL || function->calls[function->b[node]].row != 0 || function->calls[function->b[node]].body != 0));
            body.size += op != IR_PARAM && op != IR_BR;
            // The rows its calls' rebuilt descriptors and ternary intrinsics' third operands take (ir_inline_descriptor,
            // ir_inline_third), which are what an expansion writes: an optimized function's tables may hold rows no node
            // names any more.
            const bool call = op == IR_CALL;
            descriptors += call;
            extra += call ? function->calls[function->b[node]].argument_count : ir_extra_value_count(function, node);
            types += call ? function->calls[function->b[node]].parameter_count : 0;
        }
        body.descriptors = descriptors;
        body.extra = extra < BUSTER_IR_INLINE_MAX_ITEMS ? (uint32_t)extra : BUSTER_IR_INLINE_MAX_ITEMS;
        body.types = types < BUSTER_IR_INLINE_MAX_ITEMS ? (uint32_t)types : BUSTER_IR_INLINE_MAX_ITEMS;
        const uint64_t cost = (uint64_t)body.size + function->constant_count + function->address_count + function->vector_constant_count + function->row_count + function->asm_body_count + function->slot_count;
        body.cost = cost < UINT32_MAX ? (uint32_t)cost : UINT32_MAX - 1;
    }
    // A body that isn't one straight line, or one whose calls aren't all row and body calls, is the general splice's.
    if (!body.supported && control_flow && admitted)
    {
        body = (IrInlineBody){ .cost = UINT32_MAX };
        ok = ir_inline_general(function, scratch, &body);
    }
    *shape = body;
    return ok;
}

// The vector type that copies an aggregate of `size` bytes whole (#1282): one a vector register holds whole (its first
// register a vector one, no second, neither eightbyte alone), of a width `allowed` has (IrInlineOptions.vector_copies);
// else IR_VOID, for a copy by integers.
static IrType ir_inline_whole(uint8_t first, uint8_t second, bool alone, uint64_t size, uint8_t allowed)
{
    const bool whole = first != BUSTER_ABI_REGISTER_NONE && (first & 0xe0) == BUSTER_ABI_REGISTER_VECTOR && second == BUSTER_ABI_REGISTER_NONE && !alone;
    const uint32_t width = size == 16 ? 0 : size == 32 ? 1 : size == 64 ? 2 : 3;
    const IrType types[4] = { IR_V4I32, IR_V8I32, IR_V16I32, IR_VOID };
    return whole && width < 3 && ((allowed >> width) & 1) != 0 ? types[width] : IR_VOID;
}

static IrType ir_inline_argument_whole(AbiLocation location, uint64_t size, uint8_t allowed)
{
    return location.kind == BUSTER_ABI_LOCATION_REGISTERS ? ir_inline_whole(location.registers[0], location.registers[1], (abi_location_flags(location) & (BUSTER_ABI_FLAG_HIGH | BUSTER_ABI_FLAG_LOW)) != 0, size, allowed) :
                                                            IR_VOID;
}

static IrType ir_inline_result_whole(AbiReturn result, uint64_t size, uint8_t allowed)
{
    return result.kind == BUSTER_ABI_RESULT_REGISTERS ? ir_inline_whole(result.registers[0], result.registers[1], (result.flags & BUSTER_ABI_FLAG_HIGH) != 0, size, allowed) : IR_VOID;
}

// A copy's instructions and addresses (ir_inline_emit_copy's): one vector load and store, or an integer's of 8, 4, 2 or
// 1 bytes at a time, each past the first through an ADDRESS of each side. Counted from the size alone, not by its pieces:
// a call that passes a huge aggregate is refused by the bounds in constant time (#1324's review). Its pieces are size / 8
// of 8 bytes and one per set bit of the remainder's 4, 2 and 1.
static IrInlineCopies ir_inline_copy_size(uint64_t size, IrType whole)
{
    const uint64_t pieces = size / 8 + (uint64_t)__builtin_popcountll(size % 8);
    const IrInlineCopies copies = {
        .instructions = whole != IR_VOID ? 2 : pieces != 0 ? pieces * 4 - 2 : 0,
        .addresses = whole == IR_VOID && pieces != 0 ? (pieces - 1) * 2 : 0,
    };
    return copies;
}

// Whether the call at `node` of `caller` passes and returns what `callee` takes and returns by the same ABI records
// (#131, #1282): a call with records of its own and a callee with its own, neither returning through a hidden pointer, the
// same aggregate result's bytes, and argument by argument the same aggregate's bytes (a ptr to them on both sides) or the
// same type, none an argument the convention ignores. Every other call with records stays a call (IR_INLINE_ABI).
static bool ir_inline_abi_match(const IrFunction* caller, uint32_t node, const IrFunction* callee)
{
    const IrCall call = caller->calls[caller->b[node]];
    const uint32_t count = call.argument_count;
    bool match = call.abi != 0 && call.abi - 1 < caller->abi_call_count && callee->parameter_passed != 0 && !call.variadic && count == callee->parameter_count &&
                 call.parameter_count == count && (uint64_t)callee->parameter_passed - 1 + count <= callee->passed_count;
    const IrAbiCall* records = match ? &caller->abi_calls[call.abi - 1] : 0;
    match = match && (uint64_t)records->passed + count <= caller->passed_count && records->call.result.kind != BUSTER_ABI_RESULT_MEMORY &&
            callee->result_abi.kind != BUSTER_ABI_RESULT_MEMORY && records->result_size == callee->result_size &&
            (callee->result_size != 0 ? call.result_type == IR_VOID && callee->result_type == IR_PTR : call.result_type == callee->result_type);
    for (uint32_t p = 0; match && p < count; p += 1)
    {
        const IrPassed given = caller->passed[records->passed + p];
        const IrPassed taken = callee->passed[callee->parameter_passed - 1 + p];
        const uint8_t type = caller->call_types[call.type_first + p];
        match = given.size == taken.size && given.location.kind != BUSTER_ABI_LOCATION_IGNORE && taken.location.kind != BUSTER_ABI_LOCATION_IGNORE &&
                (given.size != 0 ? type == IR_PTR && callee->parameter_types[p] == IR_PTR : type == callee->parameter_types[p]);
    }
    return match;
}

// What inlining the call at `node` of `caller` adds past `callee`'s cloned body (#1282): each aggregate argument's slot,
// its address and its copy, and the aggregate result's copy into the call's destination where it has one. A general
// expansion (#2541) brackets each argument's slot with lifetime markers too, and copies no result where the callee never
// returns.
static IrInlineCopies ir_inline_copies(const IrFunction* caller, uint32_t node, const IrFunction* callee, const IrInlineBody* shape, uint8_t allowed)
{
    IrInlineCopies copies = { 0 };
    const IrCall call = caller->calls[caller->b[node]];
    if (call.abi != 0)
    {
        const IrAbiCall* records = &caller->abi_calls[call.abi - 1];
        for (uint32_t p = 0; p < call.argument_count; p += 1)
        {
            const IrPassed given = caller->passed[records->passed + p];
            if (given.size != 0)
            {
                const IrInlineCopies copy = ir_inline_copy_size(given.size, ir_inline_argument_whole(given.location, given.size, allowed));
                copies.instructions += copy.instructions + 1 + (shape->general ? 2 : 0);
                copies.addresses += copy.addresses;
                copies.slots += 1;
            }
        }
        if (callee->result_size != 0 && caller->c[node] != BUSTER_IR_NONE && (!shape->general || shape->returns != 0))
        {
            const IrInlineCopies copy = ir_inline_copy_size(callee->result_size, ir_inline_result_whole(callee->result_abi, callee->result_size, allowed));
            copies.instructions += copy.instructions;
            copies.addresses += copy.addresses;
        }
    }
    return copies;
}

static void ir_inline_threshold(const uint32_t* costs, uint32_t count, uint32_t maximum, uint8_t* selected)
{
    for (uint32_t first = 0; first < count; first += 16)
    {
        const uint32_t remaining = count - first;
        const uint32_t n = remaining < 16 ? remaining : 16;
        const __mmask16 mask = n == 16 ? UINT16_MAX : (uint16_t)((1u << n) - 1);
        const __m512i values = _mm512_maskz_loadu_epi32(mask, costs + first);
        const __mmask16 fits = mask & _mm512_cmple_epu32_mask(values, _mm512_set1_epi32((int32_t)maximum));
        _mm_mask_storeu_epi8(selected + first, mask, _mm_maskz_set1_epi8(fits, 1));
    }
}

// The side-table rows an expansion of `callee` appends to its caller past its copies' (#2541): its calls' rebuilt
// descriptors and slices (ir_inline_shape counts what its nodes name, a straight line's too: #2541 step 2 found a summary
// whose tables held a deleted call's types, which the caller's then held uninitialized), and a general body's blocks and
// ABI records.
typedef struct IrInlineRows IrInlineRows;
struct IrInlineRows
{
    uint64_t descriptors;
    uint64_t extra;
    uint64_t types;
    uint64_t blocks;
    uint64_t abi_calls;
    uint64_t passed;
};

static IrInlineRows ir_inline_rows(const IrFunction* callee, const IrInlineBody* shape)
{
    const IrInlineRows rows = {
        .descriptors = shape->descriptors,
        .extra = shape->extra,
        .types = shape->types,
        .blocks = shape->general ? (uint64_t)callee->block_count + 1 : 0,
        .abi_calls = shape->general ? callee->abi_call_count : 0,
        .passed = shape->general ? callee->passed_count : 0,
    };
    return rows;
}

// The cost sweep against a limit per call (IrInlineUnit.limits): the same masked 16-lane compare as ir_inline_threshold's,
// of two columns.
static void ir_inline_threshold_limits(const uint32_t* costs, const uint32_t* maxima, uint32_t count, uint8_t* selected)
{
    for (uint32_t first = 0; first < count; first += 16)
    {
        const uint32_t remaining = count - first;
        const uint32_t n = remaining < 16 ? remaining : 16;
        const __mmask16 mask = n == 16 ? UINT16_MAX : (uint16_t)((1u << n) - 1);
        const __m512i values = _mm512_maskz_loadu_epi32(mask, costs + first);
        const __m512i limits = _mm512_maskz_loadu_epi32(mask, maxima + first);
        const __mmask16 fits = mask & _mm512_cmple_epu32_mask(values, limits);
        _mm_mask_storeu_epi8(selected + first, mask, _mm_maskz_set1_epi8(fits, 1));
    }
}

// A general splice splits its call's block. It must not separate an asm call from a later result projection (#2144).
// Find the projections 64 nodes at a time, backwards; between them a call is protected exactly when it is after the
// earliest producer seen. Each call and projection is visited once. The decision sweep reuses its threshold bytes
// for this temporary mask, and straight-line expansions need no restriction.
static void ir_inline_asm_splices(const IrFunction* function, const uint32_t* nodes, uint32_t count, uint8_t* protected)
{
    uint32_t call = count;
    uint32_t producer = BUSTER_IR_NONE;
    for (uint32_t end = function->instruction_count; end != 0;)
    {
        const uint32_t first = end > 64 ? end - 64 : 0;
        const uint32_t remaining = end - first;
        const __mmask64 active = remaining == 64 ? (__mmask64)-1 : ((__mmask64)1 << remaining) - 1;
        const __m512i op = _mm512_maskz_loadu_epi8(active, function->op + first);
        uint64_t pending = _mm512_mask_cmpeq_epi8_mask(active, op, _mm512_set1_epi8(IR_ASM_RESULT));
        while (pending != 0)
        {
            const uint32_t lane = 63u - (uint32_t)__builtin_clzll(pending);
            const uint32_t node = first + lane;
            pending &= ~((uint64_t)1 << lane);
            while (call != 0 && nodes[call - 1] > node)
            {
                call -= 1;
                protected[call] = producer < nodes[call];
            }
            producer = function->a[node] < producer ? function->a[node] : producer;
        }
        end = first;
    }
    while (call != 0)
    {
        call -= 1;
        protected[call] = producer < nodes[call];
    }
}

static IrError ir_inline_choose(const IrInlineUnit* unit, uint32_t function, IrInlineOptions options, const IrInlineBody* shapes, Arena* scratch, IrInlineResult* result, uint64_t* charged)
{
    const uint32_t first = result->call_offsets[function];
    const uint32_t end = result->call_offsets[function + 1];
    bool ok = true;
    uint8_t* fits = ir_allocate(scratch, end - first, 1, &ok);
    uint32_t* maxima = unit->limits != 0 ? ir_allocate(scratch, end - first, 4, &ok) : 0;
    IrError error = ok ? IR_OK : IR_ERROR_MEMORY;
    const bool asm_splices = unit->functions[function].asm_body_count != 0 && first != end;
    if (ok && asm_splices)
    {
        ir_inline_asm_splices(&unit->functions[function], result->call_nodes + first, end - first, fits);
    }
    for (uint32_t call = first; ok && call < end; call += 1)
    {
        const uint32_t callee = result->callees[call];
        const uint32_t node = result->call_nodes[call];
        uint8_t decision = IR_INLINE_SELECTED;
        result->costs[call] = UINT32_MAX;
        if (!options.enabled)
        {
            decision = IR_INLINE_DISABLED;
        }
        else if (unit->functions[function].op[node] == IR_CALL_INDIRECT)
        {
            decision = IR_INLINE_INDIRECT;
        }
        else if (callee == BUSTER_IR_NONE)
        {
            decision = IR_INLINE_UNKNOWN_SYMBOL;
        }
        else if ((unit->flags[callee] & BUSTER_IR_INLINE_INTERNAL) == 0)
        {
            decision = IR_INLINE_EXTERNAL;
        }
        else if ((unit->flags[callee] & BUSTER_IR_INLINE_NOINLINE) != 0)
        {
            decision = IR_INLINE_NOINLINE;
        }
        else if ((unit->flags[callee] & BUSTER_IR_INLINE_VARIADIC) != 0)
        {
            decision = IR_INLINE_VARIADIC;
        }
        else if (!ir_inline_signature(&unit->functions[function], node, &unit->functions[callee], unit->flags[callee]))
        {
            decision = IR_INLINE_SIGNATURE;
        }
        else if (result->recursive[callee])
        {
            decision = IR_INLINE_RECURSIVE;
        }
        else if ((unit->functions[function].calls[unit->functions[function].b[node]].abi != 0 || result->functions[callee].parameter_passed != 0) &&
                 !ir_inline_abi_match(&unit->functions[function], node, &result->functions[callee]))
        {
            decision = IR_INLINE_ABI;
        }
        else
        {
            const IrFunction* body_function = &result->functions[callee];
            const IrInlineBody body = shapes[callee];
            const IrInlineCopies copies = body.supported ? ir_inline_copies(&unit->functions[function], node, body_function, &body, options.vector_copies) : (IrInlineCopies){ 0 };
            const uint64_t size = (uint64_t)body.size + copies.instructions;
            const uint64_t cost = (uint64_t)body.cost + copies.instructions + copies.addresses + copies.slots;
            decision = body.supported && size < BUSTER_IR_INLINE_MAX_ITEMS && !(body.general && asm_splices && fits[call - first]) ? IR_INLINE_SELECTED : IR_INLINE_BODY;
            result->costs[call] = decision == IR_INLINE_SELECTED && cost < UINT32_MAX ? (uint32_t)cost : UINT32_MAX;
            result->expanded_sizes[call] = decision == IR_INLINE_SELECTED ? (uint32_t)size : 0;
        }
        result->decisions[call] = decision;
    }
    if (ok)
    {
        if (first != end && maxima != 0)
        {
            // A call's limit is its callee's; one without a callee has no cost to compare (UINT32_MAX fails every limit).
            for (uint32_t call = first; call < end; call += 1)
            {
                maxima[call - first] = result->callees[call] != BUSTER_IR_NONE ? unit->limits[result->callees[call]] : 0;
            }
            ir_inline_threshold_limits(result->costs + first, maxima, end - first, fits);
        }
        else if (first != end)
        {
            ir_inline_threshold(result->costs + first, end - first, options.maximum_cost, fits);
        }
        // Appended constant and address rows are bounded like instructions: a call that would carry the caller's
        // side tables past the representation limit stays a call, rather than failing the whole unit.
        const IrFunction* caller = &unit->functions[function];
        uint64_t growth = 0;
        uint64_t constants = caller->constant_count;
        uint64_t addresses = caller->address_count;
        uint64_t slots = caller->slot_count;
        uint64_t vectors = caller->vector_constant_count;
        uint64_t rows = caller->row_count;
        uint64_t bodies = caller->asm_body_count;
        uint64_t descriptors = caller->call_count;
        uint64_t extras = caller->extra_count;
        uint64_t types = caller->call_type_count;
        uint64_t blocks = caller->block_count;
        uint64_t abi_calls = caller->abi_call_count;
        uint64_t passed = caller->passed_count;
        for (uint32_t call = first; call < end; call += 1)
        {
            if (result->decisions[call] == IR_INLINE_SELECTED)
            {
                const uint32_t size = result->expanded_sizes[call];
                const uint32_t extra = size > 1 ? size - 1 : 0;
                const IrFunction* callee = &result->functions[result->callees[call]];
                const IrInlineBody* shape = &shapes[result->callees[call]];
                const IrInlineCopies copies = ir_inline_copies(caller, result->call_nodes[call], callee, shape, options.vector_copies);
                const IrInlineRows added = ir_inline_rows(callee, shape);
                if (!fits[call - first])
                {
                    result->decisions[call] = IR_INLINE_COST;
                }
                else if (growth + extra > options.maximum_function_growth || (uint64_t)caller->instruction_count + growth + extra > BUSTER_IR_INLINE_MAX_ITEMS ||
                         *charged + extra > options.maximum_unit_instructions || constants + callee->constant_count > BUSTER_IR_INLINE_MAX_ITEMS ||
                         addresses + callee->address_count + copies.addresses > BUSTER_IR_INLINE_MAX_ITEMS || slots + callee->slot_count + copies.slots > BUSTER_IR_INLINE_MAX_ITEMS ||
                         vectors + callee->vector_constant_count > BUSTER_IR_INLINE_MAX_ITEMS || rows + callee->row_count > BUSTER_IR_INLINE_MAX_ITEMS ||
                         bodies + callee->asm_body_count > BUSTER_IR_INLINE_MAX_ITEMS || descriptors + added.descriptors > BUSTER_IR_INLINE_MAX_ITEMS || extras + added.extra > BUSTER_IR_INLINE_MAX_ITEMS ||
                         types + added.types > BUSTER_IR_INLINE_MAX_ITEMS || blocks + added.blocks > BUSTER_IR_INLINE_MAX_ITEMS || abi_calls + added.abi_calls > BUSTER_IR_INLINE_MAX_ITEMS ||
                         passed + added.passed > BUSTER_IR_INLINE_MAX_ITEMS)
                {
                    result->decisions[call] = IR_INLINE_GROWTH;
                }
                else
                {
                    growth += extra;
                    *charged += extra;
                    constants += callee->constant_count;
                    addresses += callee->address_count + copies.addresses;
                    slots += callee->slot_count + copies.slots;
                    vectors += callee->vector_constant_count;
                    rows += callee->row_count;
                    bodies += callee->asm_body_count;
                    descriptors += added.descriptors;
                    extras += added.extra;
                    types += added.types;
                    blocks += added.blocks;
                    abi_calls += added.abi_calls;
                    passed += added.passed;
                    result->inlined_calls += 1;
                }
            }
        }
    }
    return error;
}

// Where an expansion's side-table rows start in its caller: the indices its cloned nodes are rebased by (the caller's own
// nodes' are all 0), and the next descriptor, argument, fixed type and address of the rewrite.
typedef struct IrInlineBases IrInlineBases;
struct IrInlineBases
{
    uint32_t constants;
    uint32_t addresses;
    uint32_t slots;
    uint32_t vectors;
    uint32_t rows;
    uint32_t bodies;
    // A general expansion's (#2541): its callee's ABI records' and their arguments' first rows in the caller's tables.
    uint32_t abi_calls;
    uint32_t passed;
};

// A caller's expanded sites, in node order, where it has at most IrInlineOptions.add_sites of them (#2541 step 3): what
// its own operands' destinations are a step function of. A node after site k moves by `growth[k]` (the expansion's nodes
// less the call's one) and the site's own value is `result[k]` (its destination table's); a block after `block[k]` moves
// by `blocks[k]` (the expansion's blocks and its continuation's, none for a straight line).
typedef struct IrInlineSites IrInlineSites;
struct IrInlineSites
{
    uint32_t node[16];
    uint32_t growth[16];
    uint32_t result[16];
    uint32_t block[16];
    uint32_t blocks[16];
    uint32_t count;
};

typedef struct IrInlineCursor IrInlineCursor;
struct IrInlineCursor
{
    uint32_t node;
    uint32_t extra;
    uint32_t descriptors;
    uint32_t types;
    uint32_t addresses;
    uint32_t slots;
};

static void ir_inline_node(const IrFunction* source, uint32_t old, IrFunction* destination, uint32_t node, const uint32_t* values, IrInlineBases bases)
{
    const uint32_t op = source->op[old];
    const uint32_t mask = ir_value_mask(source, old);
    destination->op[node] = (uint8_t)op;
    destination->type[node] = source->type[old];
    destination->flags[node] = source->flags[old];
    destination->alignment_log2[node] = source->alignment_log2[old];
    destination->a[node] = (mask & 1) != 0 ? values[source->a[old]] : source->a[old];
    destination->b[node] = (mask & 2) != 0 ? values[source->b[old]] : source->b[old];
    destination->c[node] = (mask & 4) != 0 ? values[source->c[old]] : source->c[old];
    if (op == IR_CONST)
    {
        destination->a[node] += bases.constants;
    }
    else if (op == IR_VCONST)
    {
        destination->a[node] += bases.vectors;
    }
    else if (op == IR_STACK_ADDR || op == IR_LIFETIME)
    {
        destination->a[node] += bases.slots;
    }
    else if (op == IR_ADDRESS)
    {
        destination->c[node] += bases.addresses;
        if (source->b[old] != BUSTER_IR_NONE)
        {
            destination->b[node] = values[source->b[old]];
        }
    }
    else if (op == IR_RET && source->a[old] != BUSTER_IR_NONE)
    {
        destination->a[node] = values[source->a[old]];
    }
    else if ((op == IR_CALL || op == IR_CALL_INDIRECT || op == IR_ATOMIC_RMW) && source->c[old] != BUSTER_IR_NONE)
    {
        // An aggregate result's destination (IrAbiCall.result_size), or a compare-exchange's desired value (#1059).
        destination->c[node] = values[source->c[old]];
    }
}

// A call's fresh descriptor, argument slice and fixed-type slice at the cursor, its machine row's index rebased by `rows`
// (a row call of an expansion, #1282), and its ABI records' index by `abi_calls` (a general expansion's call, #2541; a
// caller's own and a straight line's calls keep theirs).
static void ir_inline_descriptor(const IrFunction* source, uint32_t old, IrFunction* destination, uint32_t node, const uint32_t* values, IrInlineBases bases, IrInlineCursor* cursor)
{
    IrCall descriptor = source->calls[source->b[old]];
    for (uint32_t p = 0; p < descriptor.argument_count; p += 1)
    {
        destination->extra[cursor->extra + p] = values[source->extra[descriptor.argument_first + p]];
    }
    if (descriptor.parameter_count != 0)
    {
        memcpy(destination->call_types + cursor->types, source->call_types + descriptor.type_first, descriptor.parameter_count);
    }
    descriptor.argument_first = cursor->extra;
    descriptor.type_first = cursor->types;
    descriptor.row += descriptor.row != 0 ? bases.rows : 0;
    descriptor.body += descriptor.body != 0 ? bases.bodies : 0;
    descriptor.abi += descriptor.abi != 0 ? bases.abi_calls : 0;
    cursor->extra += descriptor.argument_count;
    cursor->types += descriptor.parameter_count;
    destination->calls[cursor->descriptors] = descriptor;
    destination->b[node] = cursor->descriptors++;
}

// A ternary intrinsic's third operand, or a scatter's stored vector and mask (#1840), in fresh extra slots at the cursor,
// with its `c` naming the first.
static void ir_inline_third(const IrFunction* source, uint32_t old, IrFunction* destination, uint32_t node, const uint32_t* values, IrInlineCursor* cursor)
{
    destination->c[node] = ir_intrinsic_ternary_c(source->c[old], cursor->extra);
    for (uint32_t k = 0, extra_values = ir_extra_value_count(source, old); k < extra_values; k += 1)
    {
        destination->extra[cursor->extra++] = values[ir_extra_value(source, old, k)];
    }
}

static uint32_t ir_inline_emit(IrFunction* f, IrInlineCursor* cursor, uint32_t op, uint32_t type, uint32_t a, uint32_t b, uint32_t c)
{
    const uint32_t node = cursor->node++;
    f->op[node] = (uint8_t)op;
    f->type[node] = (uint8_t)type;
    f->flags[node] = 0;
    f->alignment_log2[node] = 0;
    f->a[node] = a;
    f->b[node] = b;
    f->c[node] = c;
    return node;
}

// `base` past `offset` bytes: base itself at 0, else an ADDRESS of a new address row.
static uint32_t ir_inline_offset(IrFunction* f, IrInlineCursor* cursor, uint32_t base, uint64_t offset)
{
    uint32_t pointer = base;
    if (offset != 0)
    {
        f->addresses[cursor->addresses] = (IrAddress){ .offset = (int64_t)offset, .scale = 1 };
        pointer = ir_inline_emit(f, cursor, IR_ADDRESS, IR_PTR, base, BUSTER_IR_NONE, cursor->addresses++);
    }
    return pointer;
}

// Copies `size` bytes from the ptr `from` to the ptr `to` (ir_inline_copy_size's instructions): one vector `whole` load and
// store, or integers of 8, 4, 2 and 1 bytes, all unaligned (neither side's alignment is known past its bytes').
static void ir_inline_emit_copy(IrFunction* f, IrInlineCursor* cursor, uint32_t from, uint32_t to, uint64_t size, IrType whole)
{
    if (whole != IR_VOID)
    {
        const uint32_t loaded = ir_inline_emit(f, cursor, IR_LOAD, whole, from, BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_inline_emit(f, cursor, IR_STORE, IR_VOID, to, loaded, BUSTER_IR_NONE);
    }
    for (uint64_t offset = 0; whole == IR_VOID && offset < size;)
    {
        const uint64_t remaining = size - offset;
        const uint32_t piece = remaining >= 8 ? 8 : remaining >= 4 ? 4 : remaining >= 2 ? 2 : 1;
        const IrType type = piece == 8 ? IR_I64 : piece == 4 ? IR_I32 : piece == 2 ? IR_I16 : IR_I8;
        const uint32_t loaded = ir_inline_emit(f, cursor, IR_LOAD, type, ir_inline_offset(f, cursor, from, offset), BUSTER_IR_NONE, BUSTER_IR_NONE);
        ir_inline_emit(f, cursor, IR_STORE, IR_VOID, ir_inline_offset(f, cursor, to, offset), loaded, BUSTER_IR_NONE);
        offset += piece;
    }
}

// The expansion of the call at `node` of `source` (the caller) into `rewritten` at the cursor: its aggregate arguments'
// copies into fresh slots (#1282), the callee's nodes but its parameters, which become the arguments (an aggregate's its
// copy's address), and its result: a COPY of its value, or its aggregate bytes copied into the call's destination.
static void ir_inline_expand(const IrFunction* source, uint32_t node, const IrFunction* callee, const uint32_t* values, uint32_t* inner_values, uint32_t* parameters,
                             IrFunction* rewritten, IrInlineBases bases, uint8_t allowed, IrInlineCursor* cursor)
{
    const IrCall descriptor = source->calls[source->b[node]];
    const IrAbiCall* records = descriptor.abi != 0 ? &source->abi_calls[descriptor.abi - 1] : 0;
    if (callee->slot_count != 0)
    {
        memcpy(rewritten->slots + bases.slots, callee->slots, (uint64_t)callee->slot_count * sizeof(IrSlot));
    }
    // Every argument's value, an aggregate's copied whether or not a parameter node reads it (ir_inline_copies counts
    // them all; a copy no one reads is dead once promoted).
    for (uint32_t p = 0; p < descriptor.argument_count; p += 1)
    {
        const uint32_t argument = values[source->extra[descriptor.argument_first + p]];
        const IrPassed given = records != 0 ? source->passed[records->passed + p] : (IrPassed){ 0 };
        parameters[p] = argument;
        if (given.size != 0)
        {
            const IrType whole = ir_inline_argument_whole(given.location, given.size, allowed);
            const uint32_t slot = cursor->slots++;
            rewritten->slots[slot] = (IrSlot){
                .size = given.size,
                .alignment = whole != IR_VOID ? (uint32_t)given.size : 8,
                .type = IR_VOID,
                .flags = BUSTER_IR_SLOT_ADDRESS_TAKEN,
            };
            const uint32_t address = ir_inline_emit(rewritten, cursor, IR_STACK_ADDR, IR_PTR, slot, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_inline_emit_copy(rewritten, cursor, argument, address, given.size, whole);
            parameters[p] = address;
        }
    }
    for (uint32_t inner = 0; inner + 1 < callee->instruction_count; inner += 1)
    {
        if (callee->op[inner] == IR_PARAM)
        {
            inner_values[inner] = parameters[callee->a[inner]];
        }
        else if (callee->op[inner] != IR_BR)
        {
            inner_values[inner] = cursor->node;
            ir_inline_node(callee, inner, rewritten, cursor->node, inner_values, bases);
            if (callee->op[inner] == IR_CALL)
            {
                ir_inline_descriptor(callee, inner, rewritten, cursor->node, inner_values, bases, cursor);
            }
            else if (ir_extra_value_count(callee, inner) != 0)
            {
                ir_inline_third(callee, inner, rewritten, cursor->node, inner_values, cursor);
            }
            cursor->node += 1;
        }
    }
    const uint32_t returned = callee->a[callee->instruction_count - 1];
    if (callee->result_size != 0 && source->c[node] != BUSTER_IR_NONE)
    {
        const IrType whole = ir_inline_result_whole(callee->result_abi, callee->result_size, allowed);
        ir_inline_emit_copy(rewritten, cursor, inner_values[returned], values[source->c[node]], callee->result_size, whole);
    }
    else if (callee->result_type != IR_VOID && callee->result_size == 0)
    {
        ir_inline_emit(rewritten, cursor, IR_COPY, callee->result_type, inner_values[returned], BUSTER_IR_NONE, BUSTER_IR_NONE);
    }
}

// The layout of the general expansion (#2541) of the call at `node` of `caller` (IrInlineLayout): the head holds each
// aggregate argument's lifetime start, slot address and copy, each unmarked callee slot's start and the br into the callee;
// the continuation its result's node, the aggregate result's copy, and the copies' and the unmarked slots' lifetime ends.
static IrInlineLayout ir_inline_layout(const IrFunction* caller, uint32_t node, const IrFunction* callee, const IrInlineBody* shape, uint8_t allowed)
{
    const IrCall call = caller->calls[caller->b[node]];
    uint64_t head = (uint64_t)shape->unmarked + 1;
    uint64_t ends = shape->unmarked;
    if (call.abi != 0)
    {
        const IrAbiCall* records = &caller->abi_calls[call.abi - 1];
        for (uint32_t p = 0; p < call.argument_count; p += 1)
        {
            const IrPassed given = caller->passed[records->passed + p];
            if (given.size != 0)
            {
                head += ir_inline_copy_size(given.size, ir_inline_argument_whole(given.location, given.size, allowed)).instructions + 2;
                ends += 1;
            }
        }
    }
    const bool result = ir_inline_result_node(callee, shape->returns);
    const bool copied = callee->result_size != 0 && caller->c[node] != BUSTER_IR_NONE && shape->returns != 0;
    const uint64_t copy = copied ? ir_inline_copy_size(callee->result_size, ir_inline_result_whole(callee->result_abi, callee->result_size, allowed)).instructions : 0;
    const uint64_t body = (uint64_t)callee->instruction_count - shape->parameters;
    const IrInlineLayout layout = {
        .head = head,
        .body = body,
        .result = result ? head + body : BUSTER_IR_NONE,
        .total = head + body + result + copy + ends,
    };
    return layout;
}

// The splice's operand kinds (IrInlineKinds) from the IR's own operand tables, which ir_value_mask reads too: a value, or an
// optional one, where the operation's operand is; and the rows and blocks that a straight line's copy rebases by
// operation (ir_inline_node).
static void ir_inline_kinds(IrInlineKinds* kinds)
{
    memset(kinds, 0, sizeof(*kinds));
    for (uint32_t op = 0; op < BUSTER_IR_OP_TABLE; op += 1)
    {
        for (uint32_t column = 0; column < 3; column += 1)
        {
            const uint32_t bit = 1u << column;
            kinds->columns[column][op] = (uint8_t)((ir_operand_table[op] & bit) != 0 ? BUSTER_IR_INLINE_VALUE : (ir_optional_table[op] & bit) != 0 ? BUSTER_IR_INLINE_OPTIONAL : BUSTER_IR_INLINE_KEEP);
        }
        kinds->rebuilt[op] = op == IR_PHI || op == IR_SWITCH || op == IR_CALL || op == IR_CALL_INDIRECT || op == IR_RET || op == IR_INTRINSIC ? BUSTER_IR_INLINE_REBUILT : 0;
    }
    kinds->columns[0][IR_CONST] = BUSTER_IR_INLINE_CONSTANT;
    kinds->columns[0][IR_VCONST] = BUSTER_IR_INLINE_VECTOR;
    kinds->columns[0][IR_STACK_ADDR] = BUSTER_IR_INLINE_SLOT;
    kinds->columns[0][IR_LIFETIME] = BUSTER_IR_INLINE_SLOT;
    kinds->columns[0][IR_BR] = BUSTER_IR_INLINE_BLOCK;
    kinds->columns[1][IR_CBR] = BUSTER_IR_INLINE_BLOCK;
    kinds->columns[2][IR_CBR] = BUSTER_IR_INLINE_BLOCK;
    kinds->columns[2][IR_ADDRESS] = BUSTER_IR_INLINE_ADDRESS;
}

// A general expansion's returns (#2541): the continuation they branch to, the result phi's slice in extra (BUSTER_IR_NONE
// where the result is no phi), how many were written and the last returned value.
typedef struct IrInlineReturns IrInlineReturns;
struct IrInlineReturns
{
    uint32_t continuation;
    uint32_t slice;
    uint32_t written;
    uint32_t single;
};

// The operands of a general expansion's node `inner` (of callee block `block`) at `at` that its columns don't give (#2541),
// in node order: a phi's slice and a switch's, their blocks rebased; a call's fresh descriptor; a ternary
// intrinsic's third operand; and a ret, which becomes a br to the continuation and gives the result its value and block.
static void ir_inline_rebuild(const IrFunction* callee, uint32_t inner, uint32_t block, IrFunction* rewritten, uint32_t at, const uint32_t* inner_values, IrInlineBases bases,
                              uint32_t block_base, IrInlineCursor* cursor, IrInlineReturns* returns)
{
    const uint32_t op = callee->op[inner];
    if (op == IR_RET)
    {
        const uint32_t value = callee->a[inner] != BUSTER_IR_NONE ? inner_values[callee->a[inner]] : BUSTER_IR_NONE;
        if (returns->slice != BUSTER_IR_NONE)
        {
            rewritten->extra[returns->slice + returns->written * 2] = block_base + block;
            rewritten->extra[returns->slice + returns->written * 2 + 1] = value;
        }
        returns->written += 1;
        returns->single = value;
        rewritten->op[at] = IR_BR;
        rewritten->type[at] = IR_VOID;
        rewritten->flags[at] = 0;
        rewritten->alignment_log2[at] = 0;
        rewritten->a[at] = returns->continuation;
        rewritten->b[at] = BUSTER_IR_NONE;
        rewritten->c[at] = BUSTER_IR_NONE;
    }
    else if (op == IR_PHI)
    {
        rewritten->a[at] = cursor->extra;
        for (uint32_t p = 0; p < callee->b[inner]; p += 1)
        {
            rewritten->extra[cursor->extra++] = callee->extra[callee->a[inner] + p * 2] + block_base;
            rewritten->extra[cursor->extra++] = inner_values[callee->extra[callee->a[inner] + p * 2 + 1]];
        }
    }
    else if (op == IR_SWITCH)
    {
        rewritten->b[at] = cursor->extra;
        rewritten->extra[cursor->extra++] = callee->extra[callee->b[inner]] + block_base;
        for (uint32_t k = 0; k < callee->c[inner]; k += 1)
        {
            rewritten->extra[cursor->extra++] = callee->extra[callee->b[inner] + 1 + k * 2] + bases.constants;
            rewritten->extra[cursor->extra++] = callee->extra[callee->b[inner] + 2 + k * 2] + block_base;
        }
    }
    else if (op == IR_CALL || op == IR_CALL_INDIRECT)
    {
        ir_inline_descriptor(callee, inner, rewritten, at, inner_values, bases, cursor);
    }
    else if (ir_extra_value_count(callee, inner) != 0)
    {
        ir_inline_third(callee, inner, rewritten, at, inner_values, cursor);
    }
}

// The PARAM nodes among a callee's nodes [first, end), 64 opcodes at a time.
static uint32_t ir_inline_parameter_count(const IrFunction* callee, uint32_t first, uint32_t end)
{
    uint32_t parameters = 0;
    for (uint32_t at = first; at < end; at += 64)
    {
        const uint32_t remaining = end - at;
        const __mmask64 active = remaining >= 64 ? ~UINT64_C(0) : (UINT64_C(1) << remaining) - 1;
        parameters += (uint32_t)__builtin_popcountll(_mm512_mask_cmpeq_epi8_mask(active, _mm512_maskz_loadu_epi8(active, callee->op + at), _mm512_set1_epi8(IR_PARAM)));
    }
    return parameters;
}

// What the splice's batches share: the callee's first values as the caller's (`head`), the bases' row, the first node
// past the parameters and the run's shift.
typedef struct IrInlineSplice IrInlineSplice;
struct IrInlineSplice
{
    const IrFunction* callee;
    const IrInlineKinds* kinds;
    IrFunction* rewritten;
    const uint32_t* inner_values;
    IrInlineCursor* cursor;
    IrInlineReturns* returns;
    IrInlineBases bases;
    uint32_t block_base;
    uint32_t shift;
    __m512i head;
    __m512i base_row;
    __m512i map_end;
    __m512i run;
};

// One batch of the splice: the callee's nodes `first` on, 16 or the body's last, at the caller's node `at`. `packed`
// takes the batch's parameters out, where it may hold some, and `wide` says that the values the table maps are more than
// its first 16. Returns the nodes written, and in *rebuilt the batch's lanes whose operands ir_inline_rebuild writes.
static inline __attribute__((always_inline)) uint32_t ir_inline_splice_batch(const IrInlineSplice* splice, uint32_t first, uint32_t at, bool packed, bool wide, uint32_t* rebuilt)
{
    const IrFunction* callee = splice->callee;
    IrFunction* rewritten = splice->rewritten;
    const uint32_t remaining = callee->instruction_count - first;
    const __mmask16 mask = remaining >= 16 ? (__mmask16)0xffff : (__mmask16)((1u << remaining) - 1);
    __m128i op = _mm_maskz_loadu_epi8(mask, callee->op + first);
    __m128i type = _mm_maskz_loadu_epi8(mask, callee->type + first);
    __m128i flags = _mm_maskz_loadu_epi8(mask, callee->flags + first);
    __m128i alignment = _mm_maskz_loadu_epi8(mask, callee->alignment_log2 + first);
    const __m512i rebuilt_kinds = ir_lookup_bytes(splice->kinds->rebuilt, op);
    const __m512i none = _mm512_set1_epi32((int32_t)BUSTER_IR_NONE);
    const uint32_t* inputs[3] = {
        callee->a,
        callee->b,
        callee->c,
    };
    __m512i operands[3];
    for (uint32_t column = 0; column < 3; column += 1)
    {
        const __m512i kind = ir_lookup_bytes(splice->kinds->columns[column], op);
        const __m512i operand = _mm512_maskz_loadu_epi32(mask, inputs[column] + first);
        const __mmask16 optional = _mm512_cmpeq_epi32_mask(kind, _mm512_set1_epi32(BUSTER_IR_INLINE_OPTIONAL)) & _mm512_cmpneq_epi32_mask(operand, none);
        const __mmask16 value = _mm512_cmpeq_epi32_mask(kind, _mm512_set1_epi32(BUSTER_IR_INLINE_VALUE)) | optional;
        const __mmask16 early = value & _mm512_cmplt_epu32_mask(operand, splice->map_end);
        __m512i rebased = _mm512_add_epi32(operand, _mm512_permutexvar_epi32(kind, splice->base_row));
        rebased = _mm512_mask_add_epi32(rebased, value, operand, splice->run);
        rebased = _mm512_mask_permutexvar_epi32(rebased, early, operand, splice->head);
        if (wide)
        {
            const __mmask16 far = early & _mm512_cmpge_epu32_mask(operand, _mm512_set1_epi32(16));
            if (far != 0)
            {
                rebased = _mm512_mask_mov_epi32(rebased, far, ir_gather32(splice->inner_values, far, operand));
            }
        }
        operands[column] = rebased;
    }
    __mmask16 stored = mask;
    if (packed)
    {
        const __mmask16 keep = _mm_mask_cmpneq_epi8_mask(mask, op, _mm_set1_epi8(IR_PARAM));
        stored = (__mmask16)((1u << (uint32_t)__builtin_popcount(keep)) - 1);
        op = _mm_maskz_compress_epi8(keep, op);
        type = _mm_maskz_compress_epi8(keep, type);
        flags = _mm_maskz_compress_epi8(keep, flags);
        alignment = _mm_maskz_compress_epi8(keep, alignment);
        operands[0] = _mm512_maskz_compress_epi32(keep, operands[0]);
        operands[1] = _mm512_maskz_compress_epi32(keep, operands[1]);
        operands[2] = _mm512_maskz_compress_epi32(keep, operands[2]);
    }
    _mm_mask_storeu_epi8(rewritten->op + at, stored, op);
    _mm_mask_storeu_epi8(rewritten->type + at, stored, type);
    _mm_mask_storeu_epi8(rewritten->flags + at, stored, flags);
    _mm_mask_storeu_epi8(rewritten->alignment_log2 + at, stored, alignment);
    _mm512_mask_storeu_epi32(rewritten->a + at, stored, operands[0]);
    _mm512_mask_storeu_epi32(rewritten->b + at, stored, operands[1]);
    _mm512_mask_storeu_epi32(rewritten->c + at, stored, operands[2]);
    *rebuilt = (uint32_t)(mask & _mm512_test_epi32_mask(rebuilt_kinds, rebuilt_kinds));
    return (uint32_t)__builtin_popcount(stored);
}

// A batch's rebuilt nodes (its lanes `rebuilt`, from the callee's node `first`), in node order; *block is the callee's
// block of the last one. `packed` reads a node's place from the table; past the parameters it is the run's shift on.
static inline __attribute__((always_inline)) void ir_inline_splice_rebuild(const IrInlineSplice* splice, uint32_t first, uint32_t rebuilt, uint32_t* block, bool packed)
{
    const IrFunction* callee = splice->callee;
    while (rebuilt != 0)
    {
        const uint32_t inner = first + (uint32_t)__builtin_ctz(rebuilt);
        while (inner >= callee->block_offsets[*block + 1])
        {
            *block += 1;
        }
        const uint32_t at = packed ? splice->inner_values[inner] : inner + splice->shift;
        ir_inline_rebuild(callee, inner, *block, splice->rewritten, at, splice->inner_values, splice->bases, splice->block_base, splice->cursor, splice->returns);
        rebuilt &= rebuilt - 1;
    }
}

// The callee's blocks at the cursor (#2541): its nodes but its parameters, in order, one run of the caller's. The four
// byte columns are copied 16 nodes a vector, and each operand column's lanes get their kinds by one table lookup of their
// opcodes (IrInlineKinds): a block or a row of a side table gets its kind's base by a permute of the bases' row, and a
// value becomes the caller's. Every node from the callee's last parameter on (IrInlineBody.mapped) moves by the run's
// shift, and so does a use of one. A value before that is a parameter, which becomes its argument, or a node among the
// parameters: `inner_values` has both, its first 16 entries by a permute and the rest by a gather (#3449). The batches
// that begin before the last parameter are packed; a callee whose parameters begin it (IrInlineBody.prefix) has none,
// since the splice starts past them. The nodes whose operands are rebuilt then go through ir_inline_rebuild in node order.
static void ir_inline_splice(const IrFunction* callee, const IrInlineBody* shape, const IrInlineKinds* kinds, IrFunction* rewritten, const uint32_t* inner_values, IrInlineBases bases,
                             uint32_t block_base, IrInlineCursor* cursor, IrInlineReturns* returns)
{
    const uint32_t parameters = shape->parameters;
    const uint32_t mapped = shape->mapped;
    const uint32_t count = callee->instruction_count;
    const uint32_t start = cursor->node;
    const uint32_t shift = start - parameters;
    // The entry begins the run. A later block that begins among the parameters has only those before it taken out, and
    // the rest move by the run's shift, 16 offsets a vector.
    rewritten->block_offsets[block_base] = start;
    uint32_t block = 1;
    uint32_t counted = 0;
    uint32_t before = 0;
    while (__builtin_expect(block < callee->block_count && callee->block_offsets[block] < mapped, 0))
    {
        const uint32_t offset = callee->block_offsets[block];
        before += ir_inline_parameter_count(callee, counted, offset);
        counted = offset;
        rewritten->block_offsets[block_base + block] = offset - before + start;
        block += 1;
    }
    while (block < callee->block_count)
    {
        const uint32_t remaining = callee->block_count - block;
        const __mmask16 mask = remaining >= 16 ? (__mmask16)0xffff : (__mmask16)((1u << remaining) - 1);
        const __m512i offsets = _mm512_add_epi32(_mm512_maskz_loadu_epi32(mask, callee->block_offsets + block), _mm512_set1_epi32((int32_t)shift));
        _mm512_mask_storeu_epi32(rewritten->block_offsets + block_base + block, mask, offsets);
        block += 16;
    }
    const uint32_t row[16] = {
        [BUSTER_IR_INLINE_BLOCK] = block_base,
        [BUSTER_IR_INLINE_CONSTANT] = bases.constants,
        [BUSTER_IR_INLINE_VECTOR] = bases.vectors,
        [BUSTER_IR_INLINE_SLOT] = bases.slots,
        [BUSTER_IR_INLINE_ADDRESS] = bases.addresses,
    };
    const IrInlineSplice splice = {
        .callee = callee,
        .kinds = kinds,
        .rewritten = rewritten,
        .inner_values = inner_values,
        .cursor = cursor,
        .returns = returns,
        .bases = bases,
        .block_base = block_base,
        .shift = shift,
        .head = _mm512_maskz_loadu_epi32(mapped >= 16 ? (__mmask16)0xffff : (__mmask16)((1u << mapped) - 1), inner_values),
        .base_row = _mm512_loadu_si512(row),
        .map_end = _mm512_set1_epi32((int32_t)mapped),
        .run = _mm512_set1_epi32((int32_t)shift),
    };
    const bool wide = mapped > 16;
    uint32_t first = shape->prefix;
    uint32_t at = start;
    uint32_t rebuilt = 0;
    block = 0;
    // The corpora's callees mostly begin with their parameters, 16 at most (#3449's census): the other batches are out
    // of the way of those.
    while (__builtin_expect(first < mapped, 0))
    {
        at += ir_inline_splice_batch(&splice, first, at, true, wide, &rebuilt);
        ir_inline_splice_rebuild(&splice, first, rebuilt, &block, true);
        first += 16;
    }
    // Past the last parameter a node's place is the run's shift on, and no batch is packed.
    if (__builtin_expect(wide, 0))
    {
        while (first < count)
        {
            ir_inline_splice_batch(&splice, first, first + shift, false, true, &rebuilt);
            ir_inline_splice_rebuild(&splice, first, rebuilt, &block, false);
            first += 16;
        }
    }
    else
    {
        while (first < count)
        {
            ir_inline_splice_batch(&splice, first, first + shift, false, false, &rebuilt);
            ir_inline_splice_rebuild(&splice, first, rebuilt, &block, false);
            first += 16;
        }
    }
    cursor->node = start + count - parameters;
}

// The general expansion (#2541) of the call at `node` of `source` (IrInlineBody.general) into `rewritten` at the cursor,
// whose block *block is the next to begin: the head (each aggregate argument's copy into a fresh slot, its lifetime
// started, as #1282's; each unmarked callee slot's lifetime started; a br to the callee's entry, which ends the caller's
// block there), the callee's blocks with its values, blocks and rows rebased and each ret a br to the continuation, and
// the continuation, which begins with the result (a phi of the returned values, a COPY of the one, an undef where the callee
// never returns; an aggregate's address, whose bytes are then copied into the call's destination) and ends the lifetimes
// it started. The caller's block goes on in it.
static void ir_inline_expand_general(const IrFunction* source, uint32_t node, const IrFunction* callee, const IrInlineBody* shape, const IrInlineKinds* kinds, const uint32_t* values,
                                     uint32_t* inner_values, uint32_t* parameters, IrFunction* rewritten, IrInlineBases bases, uint8_t allowed, IrInlineCursor* cursor,
                                     uint32_t* block)
{
    const IrCall descriptor = source->calls[source->b[node]];
    const IrAbiCall* records = descriptor.abi != 0 ? &source->abi_calls[descriptor.abi - 1] : 0;
    if (callee->slot_count != 0)
    {
        memcpy(rewritten->slots + bases.slots, callee->slots, (uint64_t)callee->slot_count * sizeof(IrSlot));
    }
    const uint32_t copies = cursor->slots;
    for (uint32_t p = 0; p < descriptor.argument_count; p += 1)
    {
        const uint32_t argument = values[source->extra[descriptor.argument_first + p]];
        const IrPassed given = records != 0 ? source->passed[records->passed + p] : (IrPassed){ 0 };
        parameters[p] = argument;
        if (given.size != 0)
        {
            const IrType whole = ir_inline_argument_whole(given.location, given.size, allowed);
            const uint32_t slot = cursor->slots++;
            rewritten->slots[slot] = (IrSlot){
                .size = given.size,
                .alignment = whole != IR_VOID ? (uint32_t)given.size : 8,
                .type = IR_VOID,
                .flags = BUSTER_IR_SLOT_ADDRESS_TAKEN,
            };
            ir_inline_emit(rewritten, cursor, IR_LIFETIME, IR_VOID, slot, 0, BUSTER_IR_NONE);
            const uint32_t address = ir_inline_emit(rewritten, cursor, IR_STACK_ADDR, IR_PTR, slot, BUSTER_IR_NONE, BUSTER_IR_NONE);
            ir_inline_emit_copy(rewritten, cursor, argument, address, given.size, whole);
            parameters[p] = address;
        }
    }
    const uint32_t copies_end = cursor->slots;
    for (uint32_t slot = 0; slot < callee->slot_count; slot += 1)
    {
        if (shape->marked[slot] == 0)
        {
            ir_inline_emit(rewritten, cursor, IR_LIFETIME, IR_VOID, bases.slots + slot, 0, BUSTER_IR_NONE);
        }
    }
    const uint32_t block_base = *block;
    IrInlineReturns returns = {
        .continuation = block_base + callee->block_count,
        .slice = BUSTER_IR_NONE,
        .single = BUSTER_IR_NONE,
    };
    ir_inline_emit(rewritten, cursor, IR_BR, IR_VOID, block_base, BUSTER_IR_NONE, BUSTER_IR_NONE);
    // Every value's place first, as the caller's: a phi may name a later value.
    uint32_t next = cursor->node;
    for (uint32_t inner = 0; inner < callee->instruction_count; inner += 1)
    {
        inner_values[inner] = callee->op[inner] == IR_PARAM ? parameters[callee->a[inner]] : next++;
    }
    const bool result = ir_inline_result_node(callee, shape->returns);
    if (result && shape->returns >= 2)
    {
        returns.slice = cursor->extra;
        cursor->extra += shape->returns * 2;
    }
    ir_inline_splice(callee, shape, kinds, rewritten, inner_values, bases, block_base, cursor, &returns);
    rewritten->block_offsets[returns.continuation] = cursor->node;
    *block = returns.continuation + 1;
    const uint32_t type = callee->result_type;
    uint32_t returned = returns.single;
    if (result)
    {
        returned = shape->returns >= 2 ? ir_inline_emit(rewritten, cursor, IR_PHI, type, returns.slice, shape->returns, BUSTER_IR_NONE) :
                   shape->returns == 1 ? ir_inline_emit(rewritten, cursor, IR_COPY, type, returns.single, BUSTER_IR_NONE, BUSTER_IR_NONE) :
                                         ir_inline_emit(rewritten, cursor, IR_UNDEF, type, BUSTER_IR_NONE, BUSTER_IR_NONE, BUSTER_IR_NONE);
    }
    if (callee->result_size != 0 && source->c[node] != BUSTER_IR_NONE && shape->returns != 0)
    {
        const IrType whole = ir_inline_result_whole(callee->result_abi, callee->result_size, allowed);
        ir_inline_emit_copy(rewritten, cursor, returned, values[source->c[node]], callee->result_size, whole);
    }
    for (uint32_t slot = copies; slot < copies_end; slot += 1)
    {
        ir_inline_emit(rewritten, cursor, IR_LIFETIME, IR_VOID, slot, 1, BUSTER_IR_NONE);
    }
    for (uint32_t slot = 0; slot < callee->slot_count; slot += 1)
    {
        if (shape->marked[slot] == 0)
        {
            ir_inline_emit(rewritten, cursor, IR_LIFETIME, IR_VOID, bases.slots + slot, 1, BUSTER_IR_NONE);
        }
    }
}

// Whether the expansion of `callee` at `source`'s call `node` is described under -g (#2541 step 3): the caller and the
// callee have sidecars and the call an origin, where the expansion's instance (IrDebugInline) is placed.
static bool ir_inline_described(const IrFunction* source, uint32_t node, const IrFunction* callee)
{
    return source->debug != NULL && callee->debug != NULL && source->debug->origins[node] != BUSTER_IR_NONE;
}

// The locals an expansion of `callee` (sidecar `callee`) gives a caller (sidecar `caller`) under -g (#2541,
// BUSTER_IR_DEBUG_BIND_INSTANCE): every one of the callee's, its own and its instances', with their bindings (*bindings)
// and regions (*regions); none where either sidecar has no bindings.
static uint32_t ir_inline_callee_locals(const IrDebugInfo* caller, const IrDebugInfo* callee, uint32_t* bindings, uint32_t* regions)
{
    const bool bound = caller != NULL && caller->binding_flags != NULL && callee != NULL && callee->binding_flags != NULL;
    *bindings = bound ? callee->binding_count : 0;
    *regions = bound ? callee->region_count : 0;
    return bound ? callee->local_count : 0;
}

// A callee's value `value` in the caller (`rewritten`), by `inner_values` (a parameter's is its argument's), of type
// `type`; NONE where it has no place there.
static uint32_t ir_inline_debug_value(const IrFunction* callee, uint32_t value, uint8_t type, const uint32_t* inner_values, const IrFunction* rewritten)
{
    const uint32_t mapped = value < callee->instruction_count ? inner_values[value] : BUSTER_IR_NONE;
    return mapped < rewritten->instruction_count && rewritten->type[mapped] == type ? mapped : BUSTER_IR_NONE;
}

// A described expansion's identities (#2541 step 3), after it: its callee's origins move past the caller's so far
// (`rewritten`'s origin_count, which grows by the callee's), each copied instruction (`inner_values`: every one of a
// general body's, a straight line's but its parameters, branches and last return) takes its callee origin there, and
// the instance and the callee's own instances, nested in it, are appended.
static void ir_inline_describe(const IrFunction* source, uint32_t node, const IrFunction* callee, uint32_t symbol, const uint32_t* inner_values, bool general,
                               uint32_t blocks, uint32_t* binding_map, IrFunction* rewritten)
{
    if (ir_inline_described(source, node, callee))
    {
        IrDebugInfo* debug = rewritten->debug;
        const IrDebugInfo* inner = callee->debug;
        const uint32_t base = debug->origin_count;
        const uint32_t call = source->debug->origins[node];
        for (uint32_t k = 0; k < callee->instruction_count; k += 1)
        {
            const bool copied = callee->op[k] != IR_PARAM && (general || (callee->op[k] != IR_BR && k + 1 < callee->instruction_count));
            if (copied && inner_values[k] < rewritten->instruction_count)
            {
                debug->origins[inner_values[k]] = inner->origins[k] != BUSTER_IR_NONE ? base + inner->origins[k] : BUSTER_IR_NONE;
            }
        }
        IrDebugInline* table = (IrDebugInline*)debug->inlines;
        const uint32_t at = debug->inline_count;
        table[at] = (IrDebugInline){
            .symbol = symbol,
            .first = base,
            .count = inner->entry_count,
            .parent = ir_debug_instance(source->debug, call),
            .call = call,
        };
        for (uint32_t j = 0; j < inner->inline_count; j += 1)
        {
            const IrDebugInline nested = inner->inlines[j];
            table[at + 1 + j] = (IrDebugInline){
                .symbol = nested.symbol,
                .first = base + nested.first,
                .count = nested.count,
                .parent = nested.parent == BUSTER_IR_NONE ? at : at + 1 + nested.parent,
                .call = base + nested.call,
            };
        }
        debug->inline_count = at + 1 + inner->inline_count;
        debug->origin_count = base + ir_debug_origin_limit(inner);
        // Its callee's locals as the caller's last (#2541, BUSTER_IR_DEBUG_BIND_INSTANCE): its own, each of its form, then
        // its own instances', each already an instance's; the callee's local j the caller's local_base + j. The bindings
        // of those of a form and their regions follow the caller's in the callee's order (`binding_map` has their places,
        // for the regions' `next`), their entries its origins moved as its instructions' were, their values and anchors
        // its values' places (an assignment whose value has none is one without a value), and its regions' blocks where
        // its blocks went: a general body's each its own (`blocks`, its first), a straight line's all the block it joined
        // (`blocks`). A local of no form (escaped, volatile, or not a scalar) is no instance's to describe, as it is none
        // of its function's: its bindings stay behind.
        uint32_t binding_count = 0;
        uint32_t region_count = 0;
        const uint32_t locals = ir_inline_callee_locals(debug, inner, &binding_count, &region_count);
        const uint32_t local_base = debug->local_count;
        const uint32_t binding_base = debug->binding_count;
        const uint32_t own = inner->local_count - (uint32_t)ir_debug_instance_locals(inner);
        table[at].local = local_base;
        table[at].local_count = locals != 0 ? own : 0;
        table[at].block_end = base + inner->first_block_end;
        for (uint32_t j = 0; j < inner->inline_count; j += 1)
        {
            table[at + 1 + j].local = local_base + inner->inlines[j].local;
            table[at + 1 + j].local_count = locals != 0 ? inner->inlines[j].local_count : 0;
            table[at + 1 + j].block_end = base + inner->inlines[j].block_end;
        }
        for (uint32_t j = 0; j < locals; j += 1)
        {
            debug->binding_flags[local_base + j] = (uint8_t)(inner->binding_flags[j] | BUSTER_IR_DEBUG_BIND_INSTANCE);
        }
        uint32_t kept = 0;
        for (uint32_t k = 0; k < binding_count; k += 1)
        {
            const IrDebugBinding binding = inner->bindings[k];
            const bool formed = binding.local < inner->local_count && (inner->binding_flags[binding.local] & ~BUSTER_IR_DEBUG_BIND_INSTANCE) != 0;
            binding_map[k] = formed ? binding_base + kept : BUSTER_IR_NONE;
            if (formed)
            {
                const uint32_t value = binding.kind == IR_DEBUG_BIND_VALUE ? ir_inline_debug_value(callee, binding.value, binding.type, inner_values, rewritten) : BUSTER_IR_NONE;
                debug->bindings[binding_base + kept] = (IrDebugBinding){
                    .literal = binding.literal,
                    .local = local_base + binding.local,
                    .entry = binding.entry != BUSTER_IR_NONE ? base + binding.entry : BUSTER_IR_NONE,
                    .value = value,
                    .anchor = binding.anchor != BUSTER_IR_NONE ? ir_inline_debug_value(callee, binding.anchor, binding.type, inner_values, rewritten) : BUSTER_IR_NONE,
                    .kind = binding.kind == IR_DEBUG_BIND_VALUE && value == BUSTER_IR_NONE ? (uint8_t)IR_DEBUG_BIND_UNAVAILABLE : binding.kind,
                    .bytes = binding.bytes,
                    .type = binding.type,
                };
                kept += 1;
            }
        }
        for (uint32_t k = 0; k < region_count; k += 1)
        {
            const IrDebugRegion region = inner->regions[k];
            const uint32_t value = region.kind == IR_DEBUG_BIND_VALUE ? ir_inline_debug_value(callee, region.value, region.type, inner_values, rewritten) : BUSTER_IR_NONE;
            const uint32_t block = region.block >= callee->block_count ? BUSTER_IR_NONE : general ? blocks + region.block : blocks;
            const bool placed = block != BUSTER_IR_NONE && (region.kind != IR_DEBUG_BIND_VALUE || value != BUSTER_IR_NONE);
            debug->regions[debug->region_count + k] = (IrDebugRegion){
                .literal = region.literal,
                .local = local_base + region.local,
                .block = block,
                .begin = base + region.begin,
                .end = base + region.end,
                .block_end = base + region.block_end,
                .value = placed ? value : BUSTER_IR_NONE,
                .next = region.next < binding_count ? binding_map[region.next] : BUSTER_IR_NONE,
                .kind = placed ? region.kind : (uint8_t)IR_DEBUG_BIND_UNAVAILABLE,
                .bytes = region.bytes,
                .type = region.type,
            };
        }
        debug->local_count = local_base + locals;
        debug->binding_count = binding_base + kept;
        debug->region_count += region_count;
    }
}

// The chosen calls in source-node order. A kept call is copied in its block's ordinary run along with row
// and asm calls. The end of this caller's audit slice also handles a body with no calls.
static uint32_t ir_inline_selected_node(const IrInlineResult* result, uint32_t* call, uint32_t end)
{
    while (*call < end && result->decisions[*call] != IR_INLINE_SELECTED)
    {
        *call += 1;
    }
    return *call < end ? result->call_nodes[*call] : BUSTER_IR_NONE;
}

// The caller's nodes [first, end) of one block, between its expanded calls, copied to the cursor (#2541's design, "The
// splice's columns"): each operand column rebased by its kind from the IR's operand tables (IrInlineKinds), a value to
// its new place (`values`), a branch's block to its target's first part (`block_first`) and any other row kept, the
// caller's own; then each rebuilt node's slice, in node order: a call's descriptor, a phi's edges (each from its
// predecessor's last part, `block_last`), a switch's targets, an indirect branch's labels, a ternary intrinsic's third
// operand. The columns 16 nodes a vector, by a table lookup of the kinds and, where the caller has few expanded sites
// (`sites`), a compare and masked add a site (a value after it moves by its growth, the site's own value is its result,
// a block after its block moves by its blocks: the design's step function, #2541 step 3), or else two masked gathers
// through the destination tables. Then the slices, a node at a time.
static void ir_inline_copy_run(const IrFunction* source, uint32_t first, uint32_t end, const IrInlineKinds* kinds, const uint32_t* values, const uint32_t* block_first,
                               const uint32_t* block_last, const IrInlineSites* sites, IrFunction* rewritten, IrInlineCursor* cursor)
{
    const uint32_t at = cursor->node;
    const __m512i none = _mm512_set1_epi32((int32_t)BUSTER_IR_NONE);
    const uint32_t* inputs[3] = {
        source->a,
        source->b,
        source->c,
    };
    uint32_t* outputs[3] = {
        rewritten->a,
        rewritten->b,
        rewritten->c,
    };
    for (uint32_t i = first; i < end; i += 16)
    {
        const uint32_t remaining = end - i;
        const __mmask16 mask = remaining >= 16 ? (__mmask16)0xffff : (__mmask16)((1u << remaining) - 1);
        const uint32_t to = at + (i - first);
        const __m128i op = _mm_maskz_loadu_epi8(mask, source->op + i);
        _mm_mask_storeu_epi8(rewritten->op + to, mask, op);
        _mm_mask_storeu_epi8(rewritten->type + to, mask, _mm_maskz_loadu_epi8(mask, source->type + i));
        _mm_mask_storeu_epi8(rewritten->flags + to, mask, _mm_maskz_loadu_epi8(mask, source->flags + i));
        _mm_mask_storeu_epi8(rewritten->alignment_log2 + to, mask, _mm_maskz_loadu_epi8(mask, source->alignment_log2 + i));
        for (uint32_t column = 0; column < 3; column += 1)
        {
            const __m512i kind = ir_lookup_bytes(kinds->columns[column], op);
            const __m512i operand = _mm512_maskz_loadu_epi32(mask, inputs[column] + i);
            const __mmask16 optional = _mm512_cmpeq_epi32_mask(kind, _mm512_set1_epi32(BUSTER_IR_INLINE_OPTIONAL)) & _mm512_cmpneq_epi32_mask(operand, none);
            const __mmask16 value = mask & (_mm512_cmpeq_epi32_mask(kind, _mm512_set1_epi32(BUSTER_IR_INLINE_VALUE)) | optional);
            const __mmask16 target = mask & _mm512_cmpeq_epi32_mask(kind, _mm512_set1_epi32(BUSTER_IR_INLINE_BLOCK));
            __m512i rebased = operand;
            if (sites != NULL)
            {
                // Every site, not only those before the run: an operand may name a value laid out after its use.
                for (uint32_t k = 0; value != 0 && k < sites->count; k += 1)
                {
                    const __m512i site = _mm512_set1_epi32((int32_t)sites->node[k]);
                    const __mmask16 after = value & _mm512_cmpgt_epu32_mask(operand, site);
                    const __mmask16 at = value & _mm512_cmpeq_epi32_mask(operand, site);
                    rebased = _mm512_mask_add_epi32(rebased, after, rebased, _mm512_set1_epi32((int32_t)sites->growth[k]));
                    rebased = _mm512_mask_mov_epi32(rebased, at, _mm512_set1_epi32((int32_t)sites->result[k]));
                }
                for (uint32_t k = 0; target != 0 && k < sites->count; k += 1)
                {
                    const __mmask16 later = target & _mm512_cmpgt_epu32_mask(operand, _mm512_set1_epi32((int32_t)sites->block[k]));
                    rebased = _mm512_mask_add_epi32(rebased, later, rebased, _mm512_set1_epi32((int32_t)sites->blocks[k]));
                }
            }
            else
            {
                rebased = _mm512_mask_i32gather_epi32(operand, value, operand, values, 4);
                rebased = _mm512_mask_i32gather_epi32(rebased, target, operand, block_first, 4);
            }
            _mm512_mask_storeu_epi32(outputs[column] + to, mask, rebased);
        }
    }
    const IrInlineBases own = { 0 };
    for (uint32_t i = first; i < end; i += 1)
    {
        const uint32_t op = source->op[i];
        const uint32_t to = at + (i - first);
        if (op == IR_CALL || op == IR_CALL_INDIRECT)
        {
            ir_inline_descriptor(source, i, rewritten, to, values, own, cursor);
        }
        else if (op == IR_PHI)
        {
            // An edge leaves its predecessor's last part.
            rewritten->a[to] = cursor->extra;
            for (uint32_t p = 0; p < source->b[i]; p += 1)
            {
                rewritten->extra[cursor->extra++] = block_last[source->extra[source->a[i] + p * 2]];
                rewritten->extra[cursor->extra++] = values[source->extra[source->a[i] + p * 2 + 1]];
            }
        }
        else if (op == IR_SWITCH)
        {
            // A branch goes to its target's first part; the cases' constants are the caller's, the first rows.
            rewritten->b[to] = cursor->extra;
            rewritten->extra[cursor->extra++] = block_first[source->extra[source->b[i]]];
            for (uint32_t k = 0; k < source->c[i]; k += 1)
            {
                rewritten->extra[cursor->extra++] = source->extra[source->b[i] + 1 + k * 2];
                rewritten->extra[cursor->extra++] = block_first[source->extra[source->b[i] + 2 + k * 2]];
            }
        }
        else if (op == IR_BR_INDIRECT && source->b[i] != BUSTER_IR_NONE)
        {
            // Its labels' list (#785), the caller's label indices, which keep their blocks.
            rewritten->b[to] = cursor->extra;
            memcpy(rewritten->extra + cursor->extra, source->extra + source->b[i], (uint64_t)source->c[i] * 4);
            cursor->extra += source->c[i];
        }
        else if (ir_extra_value_count(source, i) != 0)
        {
            ir_inline_third(source, i, rewritten, to, values, cursor);
        }
    }
    cursor->node = at + (end - first);
}

static IrError ir_inline_rewrite(const IrInlineUnit* unit, uint32_t function, Arena* output, Arena* scratch, IrInlineOptions options, const IrInlineBody* shapes, const IrInlineKinds* kinds,
                                 IrInlineResult* result)
{
    const IrFunction* source = &unit->functions[function];
    bool ok = true;
    uint32_t* values = ir_allocate(scratch, source->instruction_count, 4, &ok);
    // Each caller block's first and last blocks in the output: a general expansion (#2541) splits the block of its call,
    // whose branches in go to its first part and whose edges out leave its last. Without one they're the same, its own.
    uint32_t* block_first = ir_allocate(scratch, (uint64_t)source->block_count + 1, 4, &ok);
    uint32_t* block_last = ir_allocate(scratch, (uint64_t)source->block_count + 1, 4, &ok);
    uint32_t maximum_callee = 0;
    uint32_t maximum_parameters = 0;
    uint32_t maximum_bindings = 0;
    IrSizes sizes = {
        .constant_count = source->constant_count,
        .slot_count = source->slot_count,
        .address_count = source->address_count,
        .parameter_count = source->parameter_count,
        .label_count = source->label_count,
        .abi_call_count = source->abi_call_count,
        .passed_count = source->passed_count,
        .vector_constant_count = source->vector_constant_count,
        .row_count = source->row_count,
        .asm_body_count = source->asm_body_count,
    };
    uint32_t call = result->call_offsets[function];
    const uint32_t call_end = result->call_offsets[function + 1];
    uint32_t selected = ir_inline_selected_node(result, &call, call_end);
    // The caller's expanded sites (IrInlineSites), while they fit the add form's bound; one more and the gathers take it.
    IrInlineSites expanded = { 0 };
    uint32_t site_count = 0;
    // Under -g, the origins and instances the expanded callees bring (IrDebugInline, #2541 step 3): a site whose call has
    // an origin and whose callee has a sidecar, each callee's origins past the caller's, its instance and its own.
    uint64_t debug_origins = source->debug != NULL ? ir_debug_origin_limit(source->debug) : 0;
    uint64_t debug_inlines = source->debug != NULL ? source->debug->inline_count : 0;
    // And their callees' locals, with their bindings and regions (#2541, BUSTER_IR_DEBUG_BIND_INSTANCE).
    uint64_t debug_locals = 0;
    uint64_t debug_bindings = 0;
    uint64_t debug_regions = 0;
    for (uint32_t block = 0; ok && block < source->block_count; block += 1)
    {
        block_first[block] = (uint32_t)sizes.block_count;
        sizes.block_count += 1;
        for (uint32_t node = source->block_offsets[block]; node < source->block_offsets[block + 1]; node += 1)
        {
            const uint32_t op = source->op[node];
            if (node == selected)
            {
                const IrFunction* callee = &result->functions[result->callees[call]];
                const IrInlineBody* shape = &shapes[result->callees[call]];
                const IrInlineCopies copies = ir_inline_copies(source, node, callee, shape, options.vector_copies);
                const IrInlineRows rows = ir_inline_rows(callee, shape);
                if (shape->general)
                {
                    const IrInlineLayout layout = ir_inline_layout(source, node, callee, shape, options.vector_copies);
                    values[node] = source->type[node] == IR_VOID || layout.result == BUSTER_IR_NONE ? BUSTER_IR_NONE : (uint32_t)(sizes.instruction_count + layout.result);
                    sizes.instruction_count += result->expanded_sizes[call];
                }
                else
                {
                    sizes.instruction_count += result->expanded_sizes[call];
                    values[node] = source->type[node] == IR_VOID ? BUSTER_IR_NONE : (uint32_t)sizes.instruction_count - 1;
                }
                if (ir_inline_described(source, node, callee))
                {
                    debug_origins += ir_debug_origin_limit(callee->debug);
                    debug_inlines += 1 + (uint64_t)callee->debug->inline_count;
                    uint32_t bindings = 0;
                    uint32_t regions = 0;
                    debug_locals += ir_inline_callee_locals(source->debug, callee->debug, &bindings, &regions);
                    debug_bindings += bindings;
                    debug_regions += regions;
                    maximum_bindings = bindings > maximum_bindings ? bindings : maximum_bindings;
                }
                if (site_count < 16)
                {
                    expanded.node[site_count] = node;
                    expanded.growth[site_count] = result->expanded_sizes[call] - 1;
                    expanded.result[site_count] = values[node];
                    expanded.block[site_count] = block;
                    expanded.blocks[site_count] = rows.blocks;
                }
                site_count += 1;
                sizes.block_count += rows.blocks;
                sizes.constant_count += callee->constant_count;
                sizes.address_count += callee->address_count + copies.addresses;
                sizes.slot_count += callee->slot_count + copies.slots;
                sizes.vector_constant_count += callee->vector_constant_count;
                sizes.row_count += callee->row_count;
                sizes.asm_body_count += callee->asm_body_count;
                // A straight line's row calls (#1282), the only calls it has; a general body's calls of any kind (#2541).
                sizes.call_count += rows.descriptors;
                sizes.extra_count += rows.extra;
                sizes.call_type_count += rows.types;
                sizes.abi_call_count += rows.abi_calls;
                sizes.passed_count += rows.passed;
                maximum_callee = callee->instruction_count > maximum_callee ? callee->instruction_count : maximum_callee;
                maximum_parameters = callee->parameter_count > maximum_parameters ? callee->parameter_count : maximum_parameters;
                call += 1;
                selected = ir_inline_selected_node(result, &call, call_end);
            }
            else
            {
                values[node] = (uint32_t)sizes.instruction_count++;
                if (op == IR_CALL || op == IR_CALL_INDIRECT)
                {
                    const IrCall descriptor = source->calls[source->b[node]];
                    sizes.call_count += 1;
                    sizes.extra_count += descriptor.argument_count;
                    sizes.call_type_count += descriptor.parameter_count;
                }
                else if (op == IR_PHI)
                {
                    sizes.extra_count += (uint64_t)source->b[node] * 2;
                }
                else if (op == IR_SWITCH)
                {
                    sizes.extra_count += (uint64_t)source->c[node] * 2 + 1;
                }
                else if (op == IR_BR_INDIRECT && source->b[node] != BUSTER_IR_NONE)
                {
                    sizes.extra_count += source->c[node];
                }
                else if (ir_extra_value_count(source, node) != 0)
                {
                    sizes.extra_count += ir_extra_value_count(source, node);
                }
            }
        }
        block_last[block] = (uint32_t)sizes.block_count - 1;
    }
    expanded.count = site_count < 16 ? site_count : 16;
    IrError error = ok ? IR_OK : IR_ERROR_MEMORY;
    if (debug_origins > BUSTER_IR_INLINE_MAX_TOTAL || debug_inlines > BUSTER_IR_INLINE_MAX_ITEMS || debug_locals > BUSTER_IR_INLINE_MAX_ITEMS || debug_bindings > BUSTER_IR_INLINE_MAX_ITEMS || debug_regions > BUSTER_IR_INLINE_MAX_ITEMS || sizes.instruction_count > BUSTER_IR_INLINE_MAX_ITEMS || sizes.constant_count > BUSTER_IR_INLINE_MAX_ITEMS || sizes.address_count > BUSTER_IR_INLINE_MAX_ITEMS || sizes.extra_count > BUSTER_IR_INLINE_MAX_ITEMS ||
        sizes.call_type_count > BUSTER_IR_INLINE_MAX_ITEMS || sizes.slot_count > BUSTER_IR_INLINE_MAX_ITEMS || sizes.vector_constant_count > BUSTER_IR_INLINE_MAX_ITEMS ||
        sizes.row_count > BUSTER_IR_INLINE_MAX_ITEMS || sizes.asm_body_count > BUSTER_IR_INLINE_MAX_ITEMS || sizes.call_count > BUSTER_IR_INLINE_MAX_ITEMS || sizes.block_count > BUSTER_IR_INLINE_MAX_ITEMS ||
        sizes.abi_call_count > BUSTER_IR_INLINE_MAX_ITEMS || sizes.passed_count > BUSTER_IR_INLINE_MAX_ITEMS)
    {
        error = IR_ERROR_LIMIT;
    }
    uint32_t* inner_values = error == IR_OK ? ir_allocate(scratch, maximum_callee, 4, &ok) : 0;
    uint32_t* parameters = error == IR_OK ? ir_allocate(scratch, maximum_parameters, 4, &ok) : 0;
    // A described expansion's callee's bindings' places among the caller's (ir_inline_describe), for its regions' `next`.
    uint32_t* binding_map = error == IR_OK && maximum_bindings != 0 ? ir_allocate(scratch, maximum_bindings, 4, &ok) : 0;
    // The debug regions' blocks (IrDebugRegion.block): a block's own where it isn't split, and none where it is, whose
    // regions no longer have one block.
    uint32_t* debug_blocks = error == IR_OK && source->debug != NULL ? ir_allocate(scratch, (uint64_t)source->block_count + 1, 4, &ok) : 0;
    if (!ok)
    {
        error = IR_ERROR_MEMORY;
    }
    IrFunction rewritten = { 0 };
    if (error == IR_OK)
    {
        error = ir_create(output, &sizes, &rewritten);
    }
    if (error == IR_OK && !ir_debug_create(output, &rewritten, source->debug))
    {
        error = IR_ERROR_MEMORY;
    }
    // The caller's instances, then each described expansion's, appended in site order (ir_inline_describe).
    IrDebugInline* debug_table = error == IR_OK && rewritten.debug != NULL ? ir_allocate(output, debug_inlines, sizeof(IrDebugInline), &ok) : 0;
    if (!ok)
    {
        error = IR_ERROR_MEMORY;
    }
    else if (debug_table != 0)
    {
        if (source->debug->inline_count != 0)
        {
            memcpy(debug_table, source->debug->inlines, (uint64_t)source->debug->inline_count * sizeof(IrDebugInline));
        }
        rewritten.debug->inlines = debug_inlines != 0 ? debug_table : NULL;
        rewritten.debug->origin_count = ir_debug_origin_limit(source->debug);
    }
    // Room for the expansions' callees' locals, their bindings and their regions past the caller's (ir_inline_describe).
    if (error == IR_OK && rewritten.debug != NULL && debug_locals != 0 && rewritten.debug->binding_flags != NULL)
    {
        const IrDebugInfo* caller = source->debug;
        IrDebugBinding* bindings = ir_allocate(output, (uint64_t)caller->binding_count + debug_bindings, sizeof(IrDebugBinding), &ok);
        IrDebugRegion* regions = ir_allocate(output, (uint64_t)caller->region_count + debug_regions, sizeof(IrDebugRegion), &ok);
        uint8_t* flags = ir_allocate(output, (uint64_t)caller->local_count + debug_locals, 1, &ok);
        if (ok)
        {
            if (caller->binding_count != 0)
            {
                memcpy(bindings, rewritten.debug->bindings, (uint64_t)caller->binding_count * sizeof(IrDebugBinding));
            }
            if (caller->region_count != 0)
            {
                memcpy(regions, rewritten.debug->regions, (uint64_t)caller->region_count * sizeof(IrDebugRegion));
            }
            memcpy(flags, rewritten.debug->binding_flags, caller->local_count);
            rewritten.debug->bindings = bindings;
            rewritten.debug->regions = regions;
            rewritten.debug->binding_flags = flags;
        }
        else
        {
            error = IR_ERROR_MEMORY;
        }
    }
    if (error == IR_OK)
    {
        for (uint32_t block = 0; debug_blocks != 0 && block < source->block_count; block += 1)
        {
            debug_blocks[block] = block_first[block] == block_last[block] ? block_first[block] : BUSTER_IR_NONE;
        }
        // The caller's identities; a described expansion's instructions take its callee's origins as an instance's
        // (ir_inline_describe, after each expansion), never the caller's token, and its slots no local of the caller's.
        ir_debug_remap(source, &rewritten, values, NULL, debug_blocks);
        rewritten.result_type = source->result_type;
        rewritten.symbol_count = source->symbol_count;
        if (source->constant_count != 0)
        {
            memcpy(rewritten.constants, source->constants, (uint64_t)source->constant_count * sizeof(IrConstant));
        }
        if (source->address_count != 0)
        {
            memcpy(rewritten.addresses, source->addresses, (uint64_t)source->address_count * sizeof(IrAddress));
        }
        if (source->slot_count != 0)
        {
            memcpy(rewritten.slots, source->slots, (uint64_t)source->slot_count * sizeof(IrSlot));
        }
        if (source->vector_constant_count != 0)
        {
            memcpy(rewritten.vector_constants, source->vector_constants, (uint64_t)source->vector_constant_count * sizeof(IrSimdValue));
        }
        if (source->row_count != 0)
        {
            memcpy(rewritten.rows, source->rows, (uint64_t)source->row_count * sizeof(Tier0Operation));
        }
        if (source->asm_body_count != 0)
        {
            memcpy(rewritten.asm_bodies, source->asm_bodies, (uint64_t)source->asm_body_count * sizeof(IrAsmBody));
        }
        if (source->parameter_count != 0)
        {
            memcpy(rewritten.parameter_types, source->parameter_types, source->parameter_count);
        }
        // Its labels keep their blocks, at their first parts where a general expansion splits them; its ABI records and
        // incoming frame stay as they were, each call it keeps with its index into them.
        for (uint32_t label = 0; label < source->label_count; label += 1)
        {
            rewritten.labels[label] = source->labels[label] < source->block_count ? block_first[source->labels[label]] : source->labels[label];
        }
        if (source->abi_call_count != 0)
        {
            memcpy(rewritten.abi_calls, source->abi_calls, (uint64_t)source->abi_call_count * sizeof(IrAbiCall));
        }
        if (source->passed_count != 0)
        {
            memcpy(rewritten.passed, source->passed, (uint64_t)source->passed_count * sizeof(IrPassed));
        }
        rewritten.parameter_passed = source->parameter_passed;
        rewritten.result_size = source->result_size;
        rewritten.result_abi = source->result_abi;
        rewritten.variadic = source->variadic;
        rewritten.incoming = source->incoming;
        IrInlineBases bases = {
            .constants = source->constant_count,
            .vectors = source->vector_constant_count,
            .rows = source->row_count,
            .bodies = source->asm_body_count,
            .abi_calls = source->abi_call_count,
            .passed = source->passed_count,
        };
        IrInlineCursor cursor = {
            .addresses = source->address_count,
            .slots = source->slot_count,
        };
        call = result->call_offsets[function];
        selected = ir_inline_selected_node(result, &call, call_end);
        uint32_t new_block = 0;
        for (uint32_t block = 0; block < source->block_count; block += 1)
        {
            rewritten.block_offsets[new_block++] = cursor.node;
            for (uint32_t node = source->block_offsets[block]; node < source->block_offsets[block + 1]; node += 1)
            {
                if (node == selected)
                {
                    const IrFunction* callee = &result->functions[result->callees[call]];
                    const IrInlineBody* shape = &shapes[result->callees[call]];
                    if (callee->constant_count != 0)
                    {
                        memcpy(rewritten.constants + bases.constants, callee->constants, (uint64_t)callee->constant_count * sizeof(IrConstant));
                    }
                    if (callee->address_count != 0)
                    {
                        memcpy(rewritten.addresses + cursor.addresses, callee->addresses, (uint64_t)callee->address_count * sizeof(IrAddress));
                    }
                    if (callee->vector_constant_count != 0)
                    {
                        memcpy(rewritten.vector_constants + bases.vectors, callee->vector_constants, (uint64_t)callee->vector_constant_count * sizeof(IrSimdValue));
                    }
                    if (callee->row_count != 0)
                    {
                        memcpy(rewritten.rows + bases.rows, callee->rows, (uint64_t)callee->row_count * sizeof(Tier0Operation));
                    }
                    if (callee->asm_body_count != 0)
                    {
                        memcpy(rewritten.asm_bodies + bases.bodies, callee->asm_bodies, (uint64_t)callee->asm_body_count * sizeof(IrAsmBody));
                    }
                    // The callee's own rows first, then the copies' fresh ones after its slots and addresses.
                    bases.addresses = cursor.addresses;
                    bases.slots = cursor.slots;
                    cursor.addresses += callee->address_count;
                    cursor.slots += callee->slot_count;
                    if (shape->general)
                    {
                        // A general body's calls keep their ABI records (#2541): its records follow the caller's, each
                        // one's arguments' rows rebased to where its passed rows follow the caller's.
                        for (uint32_t k = 0; k < callee->abi_call_count; k += 1)
                        {
                            IrAbiCall records = callee->abi_calls[k];
                            records.passed += bases.passed;
                            rewritten.abi_calls[bases.abi_calls + k] = records;
                        }
                        if (callee->passed_count != 0)
                        {
                            memcpy(rewritten.passed + bases.passed, callee->passed, (uint64_t)callee->passed_count * sizeof(IrPassed));
                        }
                        const uint32_t callee_blocks = new_block;
                        ir_inline_expand_general(source, node, callee, shape, kinds, values, inner_values, parameters, &rewritten, bases, options.vector_copies, &cursor,
                                                 &new_block);
                        ir_inline_describe(source, node, callee, unit->symbols[result->callees[call]], inner_values, true, callee_blocks, binding_map, &rewritten);
                        bases.abi_calls += callee->abi_call_count;
                        bases.passed += callee->passed_count;
                    }
                    else
                    {
                        // A straight line's calls are row and body calls, which have no ABI records.
                        IrInlineBases line = bases;
                        line.abi_calls = 0;
                        ir_inline_expand(source, node, callee, values, inner_values, parameters, &rewritten, line, options.vector_copies, &cursor);
                        ir_inline_describe(source, node, callee, unit->symbols[result->callees[call]], inner_values, false, new_block - 1, binding_map, &rewritten);
                    }
                    bases.constants += callee->constant_count;
                    bases.vectors += callee->vector_constant_count;
                    bases.rows += callee->row_count;
                    bases.bodies += callee->asm_body_count;
                    call += 1;
                    selected = ir_inline_selected_node(result, &call, call_end);
                }
                else
                {
                    // The chosen node bounds the copied run, or the end of this block when the next site is later.
                    const uint32_t block_end = source->block_offsets[block + 1];
                    const uint32_t last = selected < block_end ? selected : block_end;
                    ir_inline_copy_run(source, node, last, kinds, values, block_first, block_last, site_count <= options.add_sites && site_count <= 16 ? &expanded : NULL, &rewritten,
                                       &cursor);
                    node = last - 1;
                }
            }
        }
        rewritten.block_offsets[rewritten.block_count] = cursor.node;
        result->functions[function] = rewritten;
        result->output_instructions += rewritten.instruction_count;
    }
    return error;
}

static IrCheck ir_inline_with_shapes(const IrInlineUnit* unit, Arena* output, Arena* scratch, IrInlineOptions options,
                                     const IrInlineBody* const* known, IrInlineResult* result, uint32_t* error_function)
{
    const bool arenas = output && scratch && output->base && scratch->base && output->length <= output->capacity && scratch->length <= scratch->capacity;
    const bool error_storage = error_function == 0 || (arenas && !ir_inline_tail_conflict(error_function, sizeof(*error_function), output, scratch) && !ir_inline_overlap(error_function, sizeof(*error_function), result, sizeof(*result)));
    const bool arguments = unit && result && arenas && error_storage && !ir_inline_overlap(output->base, output->capacity, scratch->base, scratch->capacity) && !ir_inline_tail_conflict(result, sizeof(*result), output, scratch);
    IrCheck check = ir_check(arguments ? IR_OK : IR_ERROR_STRUCTURE, BUSTER_IR_NONE, 0);
    const uint64_t output_mark = arguments ? output->length : 0;
    const uint64_t scratch_mark = arguments ? scratch->length : 0;
    uint32_t failed_function = BUSTER_IR_NONE;
    IrInlineResult inlined = { 0 };
    uint32_t* order = 0;
    // Each function's shape as a candidate, once its body is final (callees before callers), and the splice's tables.
    IrInlineBody* shapes = 0;
    IrInlineKinds kinds;
    ir_inline_kinds(&kinds);
    if (check.error == IR_OK)
    {
        check = ir_inline_inputs(unit, output, scratch, options, &inlined, &failed_function);
    }
    if (check.error == IR_OK)
    {
        check.error = ir_inline_components(unit, scratch, &inlined, &order);
    }
    if (check.error == IR_OK)
    {
        bool ok = true;
        shapes = ir_allocate(scratch, inlined.function_count, sizeof(IrInlineBody), &ok);
        check.error = ok ? IR_OK : IR_ERROR_MEMORY;
    }
    uint64_t charged = inlined.input_instructions;
    for (uint32_t position = 0; check.error == IR_OK && position < inlined.function_count; position += 1)
    {
        failed_function = order[position];
        const uint64_t function_mark = scratch->length;
        // A function other than the only one rewritten (IrInlineUnit.only) is a finished callee: taken as it is, its calls
        // kept.
        const bool rewritten = unit->only == 0 || unit->only - 1 == failed_function;
        for (uint32_t call = inlined.call_offsets[failed_function]; !rewritten && call < inlined.call_offsets[failed_function + 1]; call += 1)
        {
            inlined.costs[call] = UINT32_MAX;
            inlined.expanded_sizes[call] = 0;
            inlined.decisions[call] = IR_INLINE_DISABLED;
        }
        if (!rewritten)
        {
            inlined.functions[failed_function] = unit->functions[failed_function];
            inlined.output_instructions += unit->functions[failed_function].instruction_count;
        }
        check.error = rewritten ? ir_inline_choose(unit, failed_function, options, shapes, scratch, &inlined, &charged) : IR_OK;
        if (check.error == IR_OK && rewritten)
        {
            check.error = ir_inline_rewrite(unit, failed_function, output, scratch, options, shapes, &kinds, &inlined);
        }
        if (check.error == IR_OK && rewritten && !options.trusted)
        {
            const uint64_t verification_mark = scratch->length;
            IrOptimizeWork verification = { 0 };
            // The caller's CFG keeps its valid unreachable regions (a general expansion's continuation is one where its
            // callee never returns); check the same reachable SSA contract as the input, rather than deleting regions or
            // inventing dominance for dead blocks.
            check = ir_optimize_prepare(&verification, &inlined.functions[failed_function], output, scratch, true);
            const uint64_t bytes = scratch->length - scratch_mark;
            inlined.scratch_bytes = bytes > inlined.scratch_bytes ? bytes : inlined.scratch_bytes;
            arena_pop_to(scratch, verification_mark);
        }
        const uint64_t peak = scratch->length - scratch_mark;
        inlined.scratch_bytes = peak > inlined.scratch_bytes ? peak : inlined.scratch_bytes;
        arena_pop_to(scratch, function_mark);
        // A shape is read only when choosing what to inline into a later caller. In single-caller mode the
        // rewritten body is that caller, and its expanded rows and slot lifetimes need no callee summary.
        if (check.error == IR_OK && (unit->only == 0 || !rewritten))
        {
            // The emission's single-caller unit borrows finished callee bodies from immutable summaries. Its
            // saved shapes describe those very bodies, including any slot lifetime marks, for every caller.
            if (!rewritten && known != NULL && known[failed_function] != NULL)
            {
                shapes[failed_function] = *known[failed_function];
            }
            else if (!ir_inline_shape(&inlined.functions[failed_function], options.control_flow, scratch, &shapes[failed_function]))
            {
                check.error = IR_ERROR_MEMORY;
            }
        }
    }
    if (arguments)
    {
        arena_pop_to(scratch, scratch_mark);
        if (check.error == IR_OK)
        {
            failed_function = BUSTER_IR_NONE;
            inlined.retained_bytes = output->length - output_mark;
            *result = inlined;
        }
        else
        {
            arena_pop_to(output, output_mark);
        }
    }
    if (error_function != 0 && error_storage)
    {
        *error_function = failed_function;
    }
    return check;
}

static __attribute__((unused)) IrCheck ir_optimize_inline(const IrInlineUnit* unit, Arena* output, Arena* scratch, IrInlineOptions options, IrInlineResult* result, uint32_t* error_function)
{
    return ir_inline_with_shapes(unit, output, scratch, options, NULL, result, error_function);
}
