// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The CFG consumer's plan checks for Tier 1 (#143): which selected plans tier1_emit_cfg.c takes
// (tier1_liveness_validate_plan), the registers a caller may restrict it to, a parameter's incoming register, and the
// CFG it emits over. Include after lane.c, ir.c, tier1_select.c and tier1_allocate.c. The straight-line consumer's
// interval liveness that this file built from the selector's folded-use CSR went with that consumer (#5002); the
// rest of legacy Tier 1 goes under #5004.

#ifndef BUSTER_TIER1_LIVENESS_C
#define BUSTER_TIER1_LIVENESS_C

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "host_isa.h"

typedef enum Tier1LivenessError
{
    TIER1_LIVENESS_OK,
    TIER1_LIVENESS_INVALID,
    TIER1_LIVENESS_UNSUPPORTED,
    TIER1_LIVENESS_LIMIT,
    TIER1_LIVENESS_MEMORY,
} Tier1LivenessError;

static uint32_t tier1_liveness_register_mask(void)
{
    uint32_t mask = 0;
    for (uint8_t reg = 0; reg < 16; reg += 1)
    {
        mask |= tier1_select_register_allowed(reg) ? 1u << reg : 0;
    }
    return mask;
}

// A parameter's incoming register, as its class's mask: the general register of its place (tier1_select_parameter_place,
// #141) for an integer or a pointer, the xmm register's bit for a floating value, and none for one on the stack.
static uint32_t tier1_liveness_parameter_mask(const IrFunction* function, uint32_t parameter)
{
    const Tier1SelectPlace place = tier1_select_parameter_place(function, parameter);
    return place.kind == BUSTER_TIER1_PLACE_GENERAL ? 1u << tier1_select_parameter_registers[place.index] : place.kind == BUSTER_TIER1_PLACE_VECTOR ? 1u << place.index : 0;
}

// One node's checks, as the plan's validation has always made them: `block` is the node's block, whose end bounds the
// values the CFG consumer's nodes may read before their definitions, and `parameter_prefix` whether only parameters
// come before it (the straight-line consumer's rule). The batches below (tier1_liveness_batch) leave it the nodes they
// don't prove, in order, so its first error is the plan's.
static Tier1LivenessError tier1_liveness_validate_node(const Tier1SelectPlan* plan, bool phis, uint32_t node, uint32_t block, bool parameter_prefix)
{
    const IrFunction* function = plan->function;
    const uint32_t count = function->instruction_count;
    Tier1LivenessError error = TIER1_LIVENESS_OK;
    const uint32_t op = function->op[node];
    const uint32_t type = function->type[node];
    const uint32_t first = plan->effective_use_offsets[node];
    const uint32_t end = plan->effective_use_offsets[node + 1];
    if (plan->covered[node] > 1 || first > end || end > plan->effective_use_count || (plan->covered[node] && first != end))
    {
        error = TIER1_LIVENESS_INVALID;
    }
    else if ((op == IR_PHI && !phis) || (op == IR_CALL_INDIRECT && !phis) ||
             (op == IR_ASM_RESULT && (!phis || !tier1_select_asm_supported(function, function->a[node]))) ||
             (tier1_select_function_call(function, node) && !tier1_select_call_supported(function, node)) ||
             // A row call (#141) is the CFG consumer's alone (tier1_emit_cfg_row), and so is a body call (#1839,
             // tier1_emit_cfg_asm).
             (op == IR_CALL && !tier1_select_function_call(function, node) &&
              (!phis || !(tier1_select_body_call(function, node) ? tier1_select_asm_supported(function, node) : tier1_select_row_supported(function, node)))) ||
             (type != IR_VOID && tier1_select_width(type) == 0 &&
              !(phis && (tier1_select_mask_width(type) != 0 || tier1_select_float_width(type) != 0 || tier1_select_vector_width(type) != 0 || type == IR_F80))))
    {
        // A mask (#179), a floating value (#141) and a vector (#141) are the CFG consumer's alone, whose allocation has
        // the opmask and vector classes, and a long double (#141) its, whose frame objects of values hold them.
        error = TIER1_LIVENESS_UNSUPPORTED;
    }
    else if (op == IR_PHI && (plan->covered[node] || plan->patterns[node].rule != TIER1_RULE_PHI || first != end))
    {
        error = TIER1_LIVENESS_INVALID;
    }
    else if (tier1_select_body_call(function, node))
    {
        // A body call's (#1839) asm body, its index, and its register operands' effective uses alone (#2144): its
        // block's address is no register's.
        const IrCall call = function->calls[function->b[node]];
        const Tier1SelectPattern* pattern = &plan->patterns[node];
        const uint32_t passed = call.body <= function->asm_body_count ? function->asm_bodies[call.body - 1u].passed : UINT32_MAX;
        if (plan->covered[node] || pattern->rule != TIER1_RULE_ASM || pattern->immediate != call.body - 1u || pattern->fold_count != 0 || end - first != passed)
        {
            error = TIER1_LIVENESS_INVALID;
        }
        for (uint32_t operand = 0; error == TIER1_LIVENESS_OK && operand < BUSTER_TIER1_SELECT_VALUES; operand += 1)
        {
            error = pattern->values[operand] == BUSTER_IR_NONE ? error : TIER1_LIVENESS_INVALID;
        }
        const uint32_t skipped = error == TIER1_LIVENESS_OK ? call.argument_count - passed : 0;
        for (uint32_t k = 0; error == TIER1_LIVENESS_OK && k < passed; k += 1)
        {
            error = plan->effective_use_values[first + k] == function->extra[call.argument_first + skipped + k] ? error : TIER1_LIVENESS_INVALID;
        }
    }
    else if (op == IR_ASM_RESULT)
    {
        // The producer defines this snapshot at its own definition phase. The parent edge is semantic ordering,
        // not an effective machine use of the primary result.
        const Tier1SelectPattern* pattern = &plan->patterns[node];
        error = !plan->covered[node] && pattern->rule == TIER1_RULE_ASM_RESULT && pattern->immediate == function->b[node] &&
                pattern->fold_count == 0 && first == end ? error : TIER1_LIVENESS_INVALID;
        for (uint32_t operand = 0; error == TIER1_LIVENESS_OK && operand < BUSTER_TIER1_SELECT_VALUES; operand += 1)
        {
            error = pattern->values[operand] == BUSTER_IR_NONE ? error : TIER1_LIVENESS_INVALID;
        }
    }
    else if (op == IR_CALL && !tier1_select_function_call(function, node) && plan->patterns[node].rule == TIER1_RULE_FLOAT_ROW_LOAD)
    {
        // A folded row (#2829) is an ordinary memory kernel: its remaining register input and address are its
        // selected uses. Keep the original row/form and exact-width handoff checks, rather than requiring the
        // row emitter's original argument list, which includes the load this kernel has covered.
        const IrCall call = function->calls[function->b[node]];
        const Tier0Operation* row = &function->rows[call.row - 1u];
        const Tier1SelectPattern* pattern = &plan->patterns[node];
        if (plan->covered[node] || row->record_count != 1 || pattern->immediate != row->records[0].form || pattern->fold_count == 0 ||
            pattern->source_width != x86_form_description(row->records[0].form)->operand_bytes ||
            pattern->width != (tier1_select_float_width(type) | tier1_select_vector_width(type)) || pattern->values[3] != BUSTER_IR_NONE)
        {
            error = TIER1_LIVENESS_INVALID;
        }
        uint32_t use = first;
        for (uint32_t operand = 0; error == TIER1_LIVENESS_OK && operand < BUSTER_TIER1_SELECT_VALUES; operand += 1)
        {
            if (pattern->values[operand] != BUSTER_IR_NONE)
            {
                error = use < end && plan->effective_use_values[use] == pattern->values[operand] ? error : TIER1_LIVENESS_INVALID;
                use += 1;
            }
        }
        error = use == end ? error : TIER1_LIVENESS_INVALID;
    }
    else if (op == IR_CALL && !tier1_select_function_call(function, node))
    {
        // A row call's (#141) machine row, its index, and its arguments its effective uses in order.
        const IrCall call = function->calls[function->b[node]];
        const Tier1SelectPattern* pattern = &plan->patterns[node];
        if (plan->covered[node] || pattern->rule != TIER1_RULE_ROW || pattern->immediate != call.row - 1u || pattern->fold_count != 0 || end - first != call.argument_count)
        {
            error = TIER1_LIVENESS_INVALID;
        }
        for (uint32_t operand = 0; error == TIER1_LIVENESS_OK && operand < BUSTER_TIER1_SELECT_VALUES; operand += 1)
        {
            error = pattern->values[operand] == BUSTER_IR_NONE ? error : TIER1_LIVENESS_INVALID;
        }
        for (uint32_t argument = 0; error == TIER1_LIVENESS_OK && argument < call.argument_count; argument += 1)
        {
            error = plan->effective_use_values[first + argument] == function->extra[call.argument_first + argument] ? error : TIER1_LIVENESS_INVALID;
        }
    }
    else if (op == IR_CALL || op == IR_CALL_INDIRECT)
    {
        // An indirect call's callee is an effective use after its arguments, and a destination that is a pointer
        // value (#2820) the last one.
        const IrCall call = function->calls[function->b[node]];
        const Tier1SelectPattern* pattern = &plan->patterns[node];
        const uint32_t indirect = op == IR_CALL_INDIRECT;
        const uint32_t destination = tier1_select_call_destination(function, node);
        const uint32_t pointer = destination != BUSTER_IR_NONE;
        if (plan->covered[node] || pattern->rule != TIER1_RULE_CALL || pattern->immediate != function->a[node] || pattern->width != (tier1_select_width(type) | tier1_select_float_width(type)) || pattern->fold_count != 0 ||
            end - first != call.argument_count + indirect + pointer || (indirect && plan->effective_use_values[first + call.argument_count] != function->a[node]) ||
            (pointer && plan->effective_use_values[first + call.argument_count + indirect] != destination))
        {
            error = TIER1_LIVENESS_INVALID;
        }
        for (uint32_t operand = 0; error == TIER1_LIVENESS_OK && operand < BUSTER_TIER1_SELECT_VALUES; operand += 1)
        {
            if (pattern->values[operand] != BUSTER_IR_NONE)
            {
                error = TIER1_LIVENESS_INVALID;
            }
        }
        for (uint32_t argument = 0; error == TIER1_LIVENESS_OK && argument < call.argument_count; argument += 1)
        {
            if (plan->effective_use_values[first + argument] != function->extra[call.argument_first + argument])
            {
                error = TIER1_LIVENESS_INVALID;
            }
        }
    }
    else if (op == IR_UNREACHABLE)
    {
        const Tier1SelectPattern* pattern = &plan->patterns[node];
        if (plan->covered[node] || pattern->rule != TIER1_RULE_UNREACHABLE || pattern->width != 0 || pattern->fold_count != 0 || first != end)
        {
            error = TIER1_LIVENESS_INVALID;
        }
        for (uint32_t operand = 0; error == TIER1_LIVENESS_OK && operand < BUSTER_TIER1_SELECT_VALUES; operand += 1)
        {
            if (pattern->values[operand] != BUSTER_IR_NONE)
            {
                error = TIER1_LIVENESS_INVALID;
            }
        }
    }
    else if (plan->patterns[node].rule == TIER1_RULE_CALL || plan->patterns[node].rule == TIER1_RULE_UNREACHABLE || plan->patterns[node].rule == TIER1_RULE_ROW ||
             plan->patterns[node].rule == TIER1_RULE_FLOAT_ROW_LOAD ||
             plan->patterns[node].rule == TIER1_RULE_ASM || plan->patterns[node].rule == TIER1_RULE_ASM_RESULT)
    {
        error = TIER1_LIVENESS_INVALID;
    }
    else if (!phis && !plan->covered[node] && (plan->patterns[node].rule == TIER1_RULE_DIVIDE || plan->patterns[node].rule == TIER1_RULE_SHIFT))
    {
        // A division's or shift's by a register is the CFG consumer's (tier1_emit_cfg_chain); a division by a constant's
        // reciprocal takes its fixed registers in either consumer.
        error = TIER1_LIVENESS_UNSUPPORTED;
    }
    else if (tier1_select_entry_parameter(function, node) && (!parameter_prefix || plan->covered[node] || (tier1_liveness_parameter_mask(function, function->a[node]) == 0 && !phis) ||
                                (type != IR_I32 && type != IR_I64 && type != IR_PTR && !(phis && (type == IR_I1 || type == IR_I8 || type == IR_I16 || tier1_select_float_width(type) != 0)))))
    {
        error = TIER1_LIVENESS_UNSUPPORTED;
    }
    for (uint32_t use = first; error == TIER1_LIVENESS_OK && use < end; use += 1)
    {
        const uint32_t value = plan->effective_use_values[use];
        // The straight-line consumer's subset has definitions before uses even across block boundaries. The CFG
        // consumer's takes a value of a later block too, which the selector's plan has dominating its use: a computed
        // goto's dispatch block's phis, which the lowering puts last, read in the labels' blocks (#789).
        const bool later = phis && value >= function->block_offsets[block + 1];
        if (value >= count || (value >= node && !later) || plan->covered[value] || function->type[value] == IR_VOID)
        {
            error = TIER1_LIVENESS_INVALID;
        }
    }
    return error;
}

// The rule of a node's pattern, for tier1_liveness_batch's gather: the 32-bit word that holds it, and its place there.
#define BUSTER_TIER1_LIVENESS_PATTERN_WORDS (sizeof(Tier1SelectPattern) / 4)
#define BUSTER_TIER1_LIVENESS_RULE_WORD (offsetof(Tier1SelectPattern, rule) / 4)
#define BUSTER_TIER1_LIVENESS_RULE_SHIFT (offsetof(Tier1SelectPattern, rule) % 4 * 8)
_Static_assert(sizeof(Tier1SelectPattern) % 4 == 0, "the liveness batches gather patterns' rules by 32-bit words");
_Static_assert(sizeof(((Tier1SelectPattern*)0)->rule) == 1, "the liveness batches read a pattern's rule as one byte");
// The value types each consumer takes: the general registers' (and no value), and the CFG consumer's masks (#179),
// floating values and vectors (#141) and long doubles (#141) too.
#define BUSTER_TIER1_LIVENESS_GENERAL_TYPES ((1u << IR_VOID) | (1u << IR_I1) | (1u << IR_I8) | (1u << IR_I16) | (1u << IR_I32) | (1u << IR_I64) | (1u << IR_PTR))
#define BUSTER_TIER1_LIVENESS_CFG_TYPES (BUSTER_TIER1_LIVENESS_GENERAL_TYPES | BUSTER_IR_MASKS | (1u << IR_F32) | (1u << IR_F64) | (1u << IR_F80) | BUSTER_IR_VECTORS)

// Bit v of `usable` (one bit a value, in 64-bit groups) for a value v that no pattern covers and that has a type: what
// tier1_liveness_validate_node asks of every effective use's value, 64 values a step.
static void tier1_liveness_usable(const Tier1SelectPlan* plan, uint64_t* usable)
{
    const IrFunction* function = plan->function;
    const uint32_t count = function->instruction_count;
    for (uint32_t first = 0; first < count; first += 64)
    {
        const uint32_t left = count - first;
        const __mmask64 active = left >= 64 ? UINT64_MAX : (UINT64_C(1) << left) - 1;
        const __m512i covered = _mm512_maskz_loadu_epi8(active, plan->covered + first);
        const __m512i type = _mm512_maskz_loadu_epi8(active, function->type + first);
        usable[first / 64] = active & _mm512_cmpeq_epi8_mask(covered, _mm512_setzero_si512()) & _mm512_cmpneq_epi8_mask(type, _mm512_set1_epi8(IR_VOID));
    }
}

// The lanes of `count` nodes from `first` that tier1_liveness_validate_node would pass, proven 16 at a time: an
// operation other than a call, an asm result, an unreachable and a parameter (and, for the straight-line consumer, a
// phi), with at most one cover, an ordered and bounded slice of effective uses and none if covered, a type its
// consumer takes, a pattern of a rule its operation may have, and each effective use's value one before it in its
// block, or in a later block for the CFG consumer, uncovered and with a type (`usable`). Any other lane is left to
// tier1_liveness_validate_node. `block` is the first node's block; each lane's goes to `blocks`, as the scalar cursor
// found it: there are at most 16, since every block has an instruction. A use's node is the last whose slice starts at
// or before it, and a node's block the count of the blocks after the first's that start at or before it: four steps of
// a search in the register each.
static __mmask16 tier1_liveness_batch(const Tier1SelectPlan* plan, bool phis, uint32_t first, uint32_t count, uint32_t block, const uint64_t* usable, uint32_t* blocks)
{
    const IrFunction* function = plan->function;
    const uint32_t instructions = function->instruction_count;
    const __mmask16 active = (__mmask16)((1u << count) - 1u);
    const __m512i zero = _mm512_setzero_si512();
    const __m512i one = _mm512_set1_epi32(1);
    const __m512i none = _mm512_set1_epi32(-1);
    const __m512i lanes = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    const __m512i node = _mm512_add_epi32(_mm512_set1_epi32((int)first), lanes);
    const __m512i op = _mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(active, function->op + first));
    const __m512i type = _mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(active, function->type + first));
    const __m512i covered = _mm512_cvtepu8_epi32(_mm_maskz_loadu_epi8(active, plan->covered + first));
    const __m512i begin = _mm512_mask_loadu_epi32(none, active, plan->effective_use_offsets + first);
    const __m512i end = _mm512_maskz_loadu_epi32(active, plan->effective_use_offsets + first + 1);
    const __m512i words = _mm512_add_epi32(_mm512_mullo_epi32(node, _mm512_set1_epi32((int)BUSTER_TIER1_LIVENESS_PATTERN_WORDS)), _mm512_set1_epi32((int)BUSTER_TIER1_LIVENESS_RULE_WORD));
    const __m512i rule = _mm512_and_si512(_mm512_srli_epi32(_mm512_mask_i32gather_epi32(zero, active, words, plan->patterns, 4), BUSTER_TIER1_LIVENESS_RULE_SHIFT), _mm512_set1_epi32(0xff));
    // The plan's own fields.
    const __mmask16 slices = active & _mm512_cmple_epu32_mask(begin, end) & _mm512_cmple_epu32_mask(end, _mm512_set1_epi32((int)plan->effective_use_count));
    const __mmask16 uncovered = _mm512_cmpeq_epi32_mask(covered, zero);
    __mmask16 proven = slices & _mm512_cmple_epu32_mask(covered, one) & (uncovered | _mm512_cmpeq_epi32_mask(begin, end));
    // The type, and the operation with its rule.
    proven &= _mm512_test_epi32_mask(_mm512_sllv_epi32(one, type), _mm512_set1_epi32((int)(phis ? BUSTER_TIER1_LIVENESS_CFG_TYPES : BUSTER_TIER1_LIVENESS_GENERAL_TYPES)));
    const __mmask16 phi = _mm512_cmpeq_epi32_mask(op, _mm512_set1_epi32(IR_PHI));
    const __mmask16 special = _mm512_cmpeq_epi32_mask(op, _mm512_set1_epi32(IR_CALL)) | _mm512_cmpeq_epi32_mask(op, _mm512_set1_epi32(IR_CALL_INDIRECT)) |
                              _mm512_cmpeq_epi32_mask(op, _mm512_set1_epi32(IR_ASM_RESULT)) | _mm512_cmpeq_epi32_mask(op, _mm512_set1_epi32(IR_UNREACHABLE)) |
                              _mm512_cmpeq_epi32_mask(op, _mm512_set1_epi32(IR_PARAM));
    const __mmask16 own_rules = _mm512_cmpeq_epi32_mask(rule, _mm512_set1_epi32(TIER1_RULE_CALL)) | _mm512_cmpeq_epi32_mask(rule, _mm512_set1_epi32(TIER1_RULE_UNREACHABLE)) |
                                _mm512_cmpeq_epi32_mask(rule, _mm512_set1_epi32(TIER1_RULE_ROW)) | _mm512_cmpeq_epi32_mask(rule, _mm512_set1_epi32(TIER1_RULE_ASM)) |
                                _mm512_cmpeq_epi32_mask(rule, _mm512_set1_epi32(TIER1_RULE_ASM_RESULT)) |
                                _mm512_cmpeq_epi32_mask(rule, _mm512_set1_epi32(TIER1_RULE_FLOAT_ROW_LOAD));
    const __mmask16 fixed = _mm512_cmpeq_epi32_mask(rule, _mm512_set1_epi32(TIER1_RULE_DIVIDE)) | _mm512_cmpeq_epi32_mask(rule, _mm512_set1_epi32(TIER1_RULE_SHIFT));
    const __mmask16 ordinary = ~phi & ~special & ~own_rules & (phis ? (__mmask16)0xffff : (__mmask16)~(uncovered & fixed));
    const __mmask16 phi_valid = phis ? phi & uncovered & _mm512_cmpeq_epi32_mask(rule, _mm512_set1_epi32(TIER1_RULE_PHI)) & _mm512_cmpeq_epi32_mask(begin, end) : 0;
    proven &= ordinary | phi_valid;
    // Each node's block: the scalar cursor's, which counts the later blocks' starts at or before the node.
    const uint32_t* offsets = function->block_offsets;
    const uint32_t later = function->block_count - 1 - block;
    const __mmask16 starts_held = later >= BUSTER_IR_VECTOR_COUNT ? (__mmask16)0xffff : (__mmask16)((1u << later) - 1u);
    const __mmask16 ends_held = later >= BUSTER_IR_VECTOR_COUNT - 1 ? (__mmask16)0xffff : (__mmask16)((1u << (later + 1)) - 1u);
    const __m512i starts = _mm512_mask_loadu_epi32(none, starts_held, offsets + block + 1);
    const __m512i ends = _mm512_mask_loadu_epi32(none, ends_held, offsets + block + 1);
    __m512i relative = zero;
    for (uint32_t step = 8; step != 0; step >>= 1)
    {
        const __m512i probe = _mm512_permutexvar_epi32(_mm512_add_epi32(relative, _mm512_set1_epi32((int)step - 1)), starts);
        relative = _mm512_mask_add_epi32(relative, _mm512_cmple_epu32_mask(probe, node), relative, _mm512_set1_epi32((int)step));
    }
    _mm512_storeu_si512(blocks, _mm512_add_epi32(relative, _mm512_set1_epi32((int)block)));
    // The effective uses of the nodes, 16 at a time, where every node's slice is ordered and bounded: a slice a node's
    // checks refuse makes the batch's uses no range.
    if (proven != 0 && slices == active)
    {
        const __m512i block_ends = _mm512_permutexvar_epi32(relative, ends);
        const uint32_t stop = plan->effective_use_offsets[first + count];
        __mmask16 failed = 0;
        for (uint32_t at = plan->effective_use_offsets[first]; at < stop; at += BUSTER_IR_VECTOR_COUNT)
        {
            const uint32_t left = stop - at;
            const __mmask16 held = left >= BUSTER_IR_VECTOR_COUNT ? (__mmask16)0xffff : (__mmask16)((1u << left) - 1u);
            const __m512i position = _mm512_add_epi32(_mm512_set1_epi32((int)at), lanes);
            const __m512i value = _mm512_maskz_loadu_epi32(held, plan->effective_use_values + at);
            __m512i owner = zero;
            for (uint32_t step = 8; step != 0; step >>= 1)
            {
                const __m512i probe = _mm512_add_epi32(owner, _mm512_set1_epi32((int)step));
                owner = _mm512_mask_mov_epi32(owner, _mm512_cmple_epu32_mask(_mm512_permutexvar_epi32(probe, begin), position), probe);
            }
            const __mmask16 inside = held & _mm512_cmplt_epu32_mask(value, _mm512_set1_epi32((int)instructions));
            const __m512i group = _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), (__mmask8)inside, _mm512_castsi512_si256(_mm512_srli_epi32(value, 6)), usable, 8);
            const __m512i group_high = _mm512_mask_i32gather_epi64(_mm512_setzero_si512(), (__mmask8)(inside >> 8), _mm512_extracti64x4_epi64(_mm512_srli_epi32(value, 6), 1), usable, 8);
            const __m512i shift = _mm512_and_si512(value, _mm512_set1_epi32(63));
            const __mmask8 low_bits = _mm512_test_epi64_mask(_mm512_srlv_epi64(group, _mm512_cvtepu32_epi64(_mm512_castsi512_si256(shift))), _mm512_set1_epi64(1));
            const __mmask8 high_bits = _mm512_test_epi64_mask(_mm512_srlv_epi64(group_high, _mm512_cvtepu32_epi64(_mm512_extracti64x4_epi64(shift, 1))), _mm512_set1_epi64(1));
            const __mmask16 has = (__mmask16)(low_bits | (uint32_t)high_bits << 8);
            const __m512i use_node = _mm512_add_epi32(_mm512_set1_epi32((int)first), owner);
            const __mmask16 before = _mm512_cmplt_epu32_mask(value, use_node);
            const __mmask16 beyond = phis ? _mm512_cmpge_epu32_mask(value, _mm512_permutexvar_epi32(owner, block_ends)) : 0;
            // A value past the function is no gathered group's: its bit is clear.
            uint32_t bad = held & ~(has & (before | beyond));
            if (bad != 0)
            {
                uint32_t owners[BUSTER_IR_VECTOR_COUNT];
                _mm512_storeu_si512(owners, owner);
                while (bad != 0)
                {
                    failed |= 1u << owners[__builtin_ctz(bad)];
                    bad &= bad - 1;
                }
            }
        }
        proven &= (__mmask16)~failed;
    }
    else
    {
        proven = 0;
    }
    return proven;
}

// With `phis`, for the CFG consumer (tier1_emit_cfg.c), a selected phi is valid too, and so are a parameter after other
// instructions, a narrow one (which it zero-extends at the entry) and one past the registers (which it loads there from
// its incoming stack slot, #141); this file's intervals still refuse them. Each 16 nodes' batch proves the common ones
// (tier1_liveness_batch), and the rest take their own checks in order (tier1_liveness_validate_node), so that the
// first error is still the first node's; the scalar loop it replaces took sqlite3.c's --tier1 compile 0.79% of its
// cycles on the 9700X (#1379).
static Tier1LivenessError tier1_liveness_validate_plan(const Tier1SelectPlan* plan, Arena* scratch, bool phis)
{
    const IrFunction* function = plan->function;
    const uint32_t count = function->instruction_count;
    Tier1LivenessError error = TIER1_LIVENESS_OK;
    if (count > BUSTER_TIER1_ALLOCATE_MAX_INPUTS || count > BUSTER_TIER1_ALLOCATE_MAX_POSITIONS / 2 || plan->effective_use_count > BUSTER_TIER1_ALLOCATE_MAX_USES)
    {
        error = TIER1_LIVENESS_LIMIT;
    }
    else if (!plan->effective_use_offsets || (count != 0 && (!plan->covered || !plan->patterns)) || (plan->effective_use_count != 0 && !plan->effective_use_values))
    {
        error = TIER1_LIVENESS_INVALID;
    }
    else
    {
        // Dominance was already checked by the successful selector plan; this validates the borrowed IR's shape and
        // local rules without fabricating another dominance view. Mutation invalidates both the plan and this API. A plan
        // the selector published is of a function a full verification passed, which isn't repeated (#1379).
        const IrCheck check = plan->function_verified ? ir_check(IR_OK, BUSTER_IR_NONE, 0) : ir_verify(function, scratch, 0);
        if (check.error != IR_OK)
        {
            error = check.error == IR_ERROR_MEMORY ? TIER1_LIVENESS_MEMORY : TIER1_LIVENESS_INVALID;
        }
    }
    if (error == TIER1_LIVENESS_OK && (plan->effective_use_offsets[0] != 0 || plan->effective_use_offsets[count] != plan->effective_use_count))
    {
        error = TIER1_LIVENESS_INVALID;
    }
    // One bit a value, in 64-bit groups; without the room, every node takes its own checks.
    const uint64_t mark = scratch->length;
    uint64_t* usable = error == TIER1_LIVENESS_OK && count != 0 ? BUSTER_ARENA_PUSH_ARRAY(scratch, uint64_t, ((uint64_t)count + 63) / 64) : NULL;
    if (usable != NULL)
    {
        tier1_liveness_usable(plan, usable);
    }
    bool parameter_prefix = true;
    uint32_t block = 0;
    for (uint32_t first = 0; error == TIER1_LIVENESS_OK && first < count; first += BUSTER_IR_VECTOR_COUNT)
    {
        const uint32_t lanes = count - first < BUSTER_IR_VECTOR_COUNT ? count - first : BUSTER_IR_VECTOR_COUNT;
        const uint32_t active = (1u << lanes) - 1u;
        uint32_t blocks[BUSTER_IR_VECTOR_COUNT];
        const uint32_t proven = usable != NULL ? tier1_liveness_batch(plan, phis, first, lanes, block, usable, blocks) : 0;
        // The CFG consumer defines every parameter at the function's start, so anything may come first.
        const uint32_t others = phis ? 0 : active & _mm_cmpneq_epi8_mask(_mm_maskz_loadu_epi8((__mmask16)active, function->op + first), _mm_set1_epi8(IR_PARAM));
        uint32_t pending = active & ~proven;
        while (error == TIER1_LIVENESS_OK && pending != 0)
        {
            const uint32_t lane = (uint32_t)__builtin_ctz(pending);
            pending &= pending - 1;
            if (usable == NULL)
            {
                // The cursor the batch would have given.
                while (block + 1 < function->block_count && first + lane >= function->block_offsets[block + 1])
                {
                    block += 1;
                }
                blocks[lane] = block;
            }
            error = tier1_liveness_validate_node(plan, phis, first + lane, blocks[lane], parameter_prefix && (others & ((1u << lane) - 1u)) == 0);
        }
        parameter_prefix = parameter_prefix && others == 0;
        // The next batch's first node's block: its predecessor's, or the one after it.
        block = usable != NULL ? blocks[lanes - 1] : block;
        block += block + 1 < function->block_count && first + lanes >= function->block_offsets[block + 1] ? 1 : 0;
    }
    arena_pop_to(scratch, mark);
    return error;
}

// The C driver retains the verified revision's exact CFG through emission. Other callers take
// the ordinary validating CFG builder. Neither consumer stores pointers into the borrowed graph.
static IrError tier1_liveness_cfg(const IrFunction* function, const IrCfg* verified_cfg, Arena* arena, Arena* scratch, IrCfg* result)
{
    if (verified_cfg == NULL)
    {
        return ir_build_cfg(function, arena, scratch, result);
    }
    *result = *verified_cfg;
    return IR_OK;
}

#endif
