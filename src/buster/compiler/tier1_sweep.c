// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4410 (#4336's step 1, #4339's forward sweep): Tier 1's back end as two passes over a selected plan, in place of the
// CFG consumer's liveness, intervals, allocation over the CFG and emission (tier1_emit_cfg.c). --tier1-sweeps=back
// sends a function here; one with anything outside the sweeps' slice is refused whole (TIER1_EMIT_UNSUPPORTED, with a
// Tier1SweepRefusal), and its caller compiles it by tier1_emit_function_cfg on the same plan. Include after
// tier1_emit.c.
//
// The order (tier1_sweep_order), from the CFG alone: the blocks in reverse postorder, so that every block but a loop's
// header starts after its predecessors, a block's fall-through successor visited last so that it follows; and each
// block's frequency, an estimate: the entry's flow split evenly at each branch, times eight for each loop around a
// block, a retreating edge's target being a header and its loop the order's interval to its last latch.
//
// The backward pass (tier1_sweep_liveness):
//   - A value is a selected node with a result. One read outside its block, or by a phi from another block, is
//     global: its live-in blocks are found by walking predecessors from each such use up to its definition, as SSA
//     allows without a fixed point, into one bit row a block. A recomputed value (below) is never global.
//   - Each block is then scanned from its end with the values live out of it: every effective use gets the position
//     of its value's next use (in the block, at its end for a successor's phi, "far" for one that is only live out,
//     or none), every definition its first use, each block the first uses of the values live into it, each value
//     whether a call lies inside its range, its weight (its uses' blocks' frequencies summed), its hint (the register
//     a call's argument or a return wants it in) and the phi that reads it along an edge.
//
// The forward pass (tier1_sweep_function), over the blocks in that order:
//   - A value has one register from its definition until something evicts it. An evicted value is stored where it is
//     first put out (tier1_sweep_save): a path that never puts it out pays nothing. Which slots hold their values is
//     the path's state, one bit a global value, and a block's as it starts is its first predecessor's; another
//     predecessor that has not stored a value the block expects in its slot stores it on its edge. A value put out
//     where the code runs more often than its definition is stored once instead, right after its definition (a late
//     record, placed in the finish), and its slot is right wherever it is live.
//   - The callee-saved registers go by weight. A value that lives across a call asks for one where the frame saves a
//     free one already or its weight is more than a register's save and restore; where none is free, a definition
//     takes the lightest holder's if it weighs twice as much, and the holder moves to a register the calls clobber
//     or to its slot (tier1_sweep_steal). A parameter that asks for one moves there at the entry. A value loaded
//     back after a call takes none for its own sake.
//   - The loop rule (tier1_sweep_enter): into a loop that calls on most of its turns (its calling blocks' frequency
//     at least half its header's), a value in a register the calls clobber that lives across one and is read less
//     than once a turn starts in its slot, and is loaded where a turn reads it; in its register it would be loaded
//     again on every edge back to the header.
//   - A constant, a frame object's address, a symbol's, and a short chain of copies and constant offsets from one are
//     recomputed where they are read, by their own nodes' records into the register the reader wants: they take no
//     register between their uses, no slot and no store.
//   - A block starts from the registers of its first predecessor emitted, less what is dead there, with its phis in
//     registers their operands leave or free ones. Every other predecessor conforms on its edge by one parallel
//     move, before its jump or in a stub after its branch. A block no emitted block reaches starts with every value
//     in its slot.
//   - A node's operands are brought into registers where they aren't (a load from the slot, or the recomputation),
//     evicting the value whose next use is farthest; its result takes the register its first use wants where that
//     is free (a call's argument's, a return's: the backward pass's hints), else the register of the phi that reads
//     it along an edge, else a dying operand's, else a free one of the kind it asks for, else an eviction's. A call's arguments move by the existing sequence
//     (tier1_emit_call); the values live past it in caller-saved registers leave them, and none is loaded back until
//     it is read. A fixed-register rule (a division, a shift by a register) empties its registers the same way.
//   - Records are written by the existing rule expansion (tier1_select_holes, tier1_select_expand). A frame place is
//     written with a placeholder and patched in the finish.
//
// The finish (tier1_sweep_finish): the frame's plan (tier1_frame_plan) from the slots used and the frame objects, the
// places patched, then one copy, block by block as the layout has them, that puts the prologue first, each late store
// after its value's definition and each return's epilogue before its ret, gives each jump to a computed goto's
// dispatch block that block's indirect jump (tier1_emit_cfg_dispatch's copies), and maps the branch columns,
// references, labels and exits to the new indices.
//
// What it leaves to the CFG consumer, each refused by name: ABI records (by-value aggregates), variadic definitions,
// the dynamic stack, long double, the 128-bit integers, vectors, masks, machine rows, asm bodies, an entry block with
// predecessors, source rows (-g) and the certificates (--verify). The 16-byte vectors an aggregate's copy loads, joins
// by phi, and stores are written (16-byte slots, the vector class's forms at the target's encoding) and taken by
// default (BUSTER_TIER1_SWEEP_OFF_VECTORS turns them off). Every pass here is ordered: #4336 has the argument.

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define BUSTER_TIER1_SWEEP_NONE UINT32_MAX
// A next use past the block for a value that is live out of it, weighted cross-block base/penalties, and none.
#define BUSTER_TIER1_SWEEP_OUT_BASE 0x10000000u
#define BUSTER_TIER1_SWEEP_COLD_PENALTY 0x01000000u
#define BUSTER_TIER1_SWEEP_LOOP_EXIT_PENALTY 0x04000000u
#define BUSTER_TIER1_SWEEP_FAR 0x7fffffffu
#define BUSTER_TIER1_SWEEP_DEAD UINT32_MAX
// Register locations are tier1_cfg.c's: a general register's number, an xmm register's 32 + n.
#define BUSTER_TIER1_SWEEP_LOCATIONS 48u
#define BUSTER_TIER1_SWEEP_GENERAL 0u
#define BUSTER_TIER1_SWEEP_VECTOR 1u
#define BUSTER_TIER1_SWEEP_CALLER UINT64_C(0x7c7)
#define BUSTER_TIER1_SWEEP_VECTORS (UINT64_C(0x7fff) << 32)
#define BUSTER_TIER1_SWEEP_RESIDENT_CAND 0xfeu
// A move's location past the registers: a value's slot, its number added, or a class's temporary slot.
#define BUSTER_TIER1_SWEEP_SLOT 0x1000u
#define BUSTER_TIER1_SWEEP_TEMPORARY 0x800u
// The most a function may give the bit rows of its global values' liveness (blocks times words), past which it is
// the CFG consumer's.
#define BUSTER_TIER1_SWEEP_MAX_ROW_WORDS (UINT64_C(1) << 24)
// The most links a recomputed value's chain has (tier1_sweep_link).
#define BUSTER_TIER1_SWEEP_CHAIN 8u
// A loop's estimated turns, as a shift, and the deepest nesting the estimate multiplies by.
#define BUSTER_TIER1_SWEEP_LOOP_TURNS_SHIFT 3u
#define BUSTER_TIER1_SWEEP_LOOP_DEPTH 6u
// The weight past which a value that lives across calls is worth a callee-saved register the frame doesn't save yet
// (its push and its pop, once a call of the function), and how many times a holder's weight a value's must be to take
// its callee-saved register from it.
#define BUSTER_TIER1_SWEEP_SAVE_WEIGHT 2.0f
#define BUSTER_TIER1_SWEEP_STEAL_WEIGHT 2.0f
// --tier1-sweeps=back:FIRST-LAST:MASK's parts (a prototype's aid, to find the part behind a difference). Turned off
// by their bits: a definition's taking of a lighter holder's callee-saved register, the loop rule, the weights (a
// value that lives across a call then asks for a callee-saved register whatever it weighs), the stores where a value
// is first put out (each is then stored after its definition), a definition into the register its phi has, the 16-byte
// vectors of aggregates' copies, spill folding, real-interval slot coloring, and weighted cross-block next uses (#4410).
#define BUSTER_TIER1_SWEEP_OFF_STEAL 0x01u
#define BUSTER_TIER1_SWEEP_OFF_LOOP_RULE 0x02u
#define BUSTER_TIER1_SWEEP_OFF_WEIGHTS 0x04u
#define BUSTER_TIER1_SWEEP_OFF_LAZY_STORES 0x08u
#define BUSTER_TIER1_SWEEP_OFF_PHI_HINTS 0x10u
#define BUSTER_TIER1_SWEEP_OFF_VECTORS 0x20u
#define BUSTER_TIER1_SWEEP_OFF_SPILL_FOLD 0x40u
#define BUSTER_TIER1_SWEEP_OFF_SLOT_COLOR 0x80u
#define BUSTER_TIER1_SWEEP_OFF_WEIGHTED_NEXT 0x200u

#define BUSTER_TIER1_SWEEP_VALUE 0x01u
#define BUSTER_TIER1_SWEEP_CROSSES 0x02u
#define BUSTER_TIER1_SWEEP_RECOMPUTED 0x04u
// SPILLED: the value has a slot. AT_DEFINITION: the finish stores it there once, right after its definition, so the
// slot holds it wherever it is live. STORED: a value no block but its own reads is in its slot from here on.
#define BUSTER_TIER1_SWEEP_SPILLED 0x08u
#define BUSTER_TIER1_SWEEP_PHI_MEMORY 0x10u
#define BUSTER_TIER1_SWEEP_FLOAT 0x20u
#define BUSTER_TIER1_SWEEP_AT_DEFINITION 0x40u
#define BUSTER_TIER1_SWEEP_STORED 0x80u

// Where a value's store goes: after a record, at a block's start, or after the entry's records.
#define BUSTER_TIER1_SWEEP_ANCHOR_NONE 0u
#define BUSTER_TIER1_SWEEP_ANCHOR_AFTER 1u
#define BUSTER_TIER1_SWEEP_ANCHOR_BLOCK 2u
#define BUSTER_TIER1_SWEEP_ANCHOR_ENTRY 3u
#define BUSTER_TIER1_SWEEP_ANCHOR_SHIFT 30u
#define BUSTER_TIER1_SWEEP_ANCHOR_INDEX ((1u << BUSTER_TIER1_SWEEP_ANCHOR_SHIFT) - 1)

// A record's frame place, patched in the finish: a value's slot, a frame object, a class's temporary slot or an
// incoming stack slot, with its number.
#define BUSTER_TIER1_SWEEP_PATCH_SLOT 0u
#define BUSTER_TIER1_SWEEP_PATCH_OBJECT 1u
#define BUSTER_TIER1_SWEEP_PATCH_TEMPORARY 2u
#define BUSTER_TIER1_SWEEP_PATCH_INCOMING 3u

typedef enum Tier1SweepRefusal
{
    TIER1_SWEEP_TAKEN,
    TIER1_SWEEP_OPTION,
    TIER1_SWEEP_RECORDS,
    TIER1_SWEEP_VARIADIC,
    TIER1_SWEEP_TYPE,
    TIER1_SWEEP_RULE,
    TIER1_SWEEP_OPERATION,
    TIER1_SWEEP_ENTRY,
    TIER1_SWEEP_FRAME,
    TIER1_SWEEP_SIZE,
    TIER1_SWEEP_LABELS,
    TIER1_SWEEP_SYMBOL,
    TIER1_SWEEP_REFUSALS
} Tier1SweepRefusal;

static const char* const tier1_sweep_refusal_names[TIER1_SWEEP_REFUSALS] = {
    "taken",
    "option",
    "abi-records",
    "variadic-definition",
    "type",
    "rule",
    "operation",
    "entry-predecessors",
    "frame",
    "size",
    "labels",
    "symbol-access",
};

// What the sweeps made of a function: why they refused it, and for an error of their own the line that found it.
typedef struct Tier1SweepOutcome Tier1SweepOutcome;
struct Tier1SweepOutcome
{
    Tier1SweepRefusal refusal;
    uint32_t line;
};

typedef struct Tier1SweepPatch Tier1SweepPatch;
struct Tier1SweepPatch
{
    uint32_t record;
    uint32_t kind;
    uint32_t index;
};

// An edge's moves: each class's sources and destinations (register locations, slots and temporaries), and the
// recomputations, which run after them.
#define BUSTER_TIER1_SWEEP_MOVES (BUSTER_TIER1_SWEEP_LOCATIONS + 16u)
typedef struct Tier1SweepMoves Tier1SweepMoves;
struct Tier1SweepMoves
{
    uint32_t sources[2][BUSTER_TIER1_SWEEP_MOVES];
    uint32_t destinations[2][BUSTER_TIER1_SWEEP_MOVES];
    uint32_t count[2];
    uint32_t recomputed_values[BUSTER_TIER1_SWEEP_MOVES];
    uint32_t recomputed_destinations[BUSTER_TIER1_SWEEP_MOVES];
    uint32_t recomputed;
    // The values the successor expects in their slots that this path has not stored: each from its register, first.
    uint32_t stores[BUSTER_TIER1_SWEEP_LOCATIONS];
    uint32_t store_count;
    bool overflowed;
};

typedef struct Tier1Sweep Tier1Sweep;
struct Tier1Sweep
{
    const Tier1SelectPlan* plan;
    const IrFunction* function;
    const IrCfg* cfg;
    const Tier1EmitOptions* options;
    const uint8_t* allowed;
    Arena* output;
    Arena* scratch;
    Tier1EmitResult* emitted;
    Tier1EmitBuffer buffer;
    Tier1SelectRequests requests;
    uint32_t count;
    uint32_t blocks;
    Tier1EmitError error;
    uint32_t error_node;
    uint32_t error_line;
    Tier1SweepRefusal refusal;
    // By node: its location or UINT8_MAX (the holes read it), its flags, its next use as the sweep stands, its first use
    // after its definition, its slot, where its store goes and the register it is defined in.
    uint8_t* registers;
    uint8_t* flags;
    uint32_t* next_use;
    uint32_t* def_next;
    uint32_t* home;
    uint32_t* anchor;
    uint8_t* def_register;
    // By slot: whether it holds a 16-byte vector (a v4i32, which an aggregate's copy loads and stores), stored and
    // loaded whole; `wide` where the function has one, whose vector class's temporary slot is then 16 bytes too; and
    // the vector class's encoding at the plan's target (tier1_select_class_forms').
    uint8_t* slot_wide;
    bool wide;
    uint32_t encoding;
    // By node: the register its first use wants it in (a call's argument's, a return's, or the one a two-address reader's
    // own first use wants), where `hint_at` is that use's node; UINT8_MAX for none.
    uint8_t* hint;
    uint32_t* hint_at;
    // By node: its uses' blocks' frequencies summed, the measure of what its register is worth, plus call-crossing
    // weight, static call/read counts, and fixed-register avoidance mask.
    float* weight;
    float* call_weight;
    uint16_t* static_calls;
    uint16_t* static_reads;
    uint8_t* avoid_fixed;
    uint8_t* resident_reg;
    // By node: a phi that reads it along an edge out of a block (the highest-frequency edge's phi), and by phi the
    // register its block's entry state gives it, UINT8_MAX in its slot or before the state is set.
    uint32_t* phi_of;
    float* phi_of_freq;
    uint8_t* phi_register;
    // Phi-webs and forward register coalescing across arms/phis.
    uint32_t* phi_web;
    uint8_t* web_reg;
    uint8_t* web_hint;
    uint8_t* web_flags;
    uint32_t* web_slot;
    // The parts turned off (BUSTER_TIER1_SWEEP_OFF_*).
    uint32_t off;
    // By effective use: its value's next use after it.
    uint32_t* use_next;
    // The global values: each one's number, the values by number, and each block's live-in row of `words` words.
    uint32_t* global_ids;
    uint32_t* global_values;
    uint32_t globals;
    uint32_t words;
    uint64_t* live_in;
    uint64_t* live;
    // The global values whose slots hold them, by id: `stored` on the path being swept, `stored_in` as each block starts
    // (a row a block, as `live_in`), and `always` those a slot holds wherever they are live (AT_DEFINITION, PHI_MEMORY).
    uint64_t* stored;
    uint64_t* stored_in;
    uint64_t* always;
    // Each block's estimated frequency, base flow without loop turns, place and cumulative start in RPO order, loop
    // depth, exit-only status, and peak live counts.
    double* frequency;
    double* base_flow;
    uint32_t* place;
    uint32_t* rpo_block_start;
    uint32_t* loop_depth;
    uint8_t* block_exits_func;
    uint32_t* block_peak;
    // By block: whether it has a call (the backward pass's), and whether it is the header of a loop that calls on most
    // of its turns: the calling blocks of its interval run, by the estimate, at least half as often as it does.
    uint8_t* block_calls;
    uint8_t* loop_calls;
    // The sweep's order of the blocks from place `ordered` on (tier1_sweep_order), the blocks it reaches, and by header
    // its loop's last place plus one.
    uint32_t* order;
    uint32_t* layout;
    uint32_t* layout_pos;
    uint32_t ordered;
    uint8_t* visited;
    uint32_t* loop_end;
    bool has_loops;
    // Each block's values live into it that it reads, with their first uses, read counts, and crossing flags; plus def-block
    // reads/crosses and [min, max) RPO lifetime positions (2 positions per node).
    uint32_t* first_offsets;
    uint32_t* first_values;
    uint32_t* first_positions;
    uint16_t* first_counts;
    uint8_t* first_crosses;
    uint16_t* def_local_reads;
    uint8_t* def_local_crosses;
    uint32_t* val_min_pos;
    uint32_t* val_max_pos;
    uint32_t* slot_value;
    uint32_t* slot_min_pos;
    uint32_t* slot_max_pos;
    float* slot_hotness;
    uint8_t* slot_referenced;
    uint8_t* val_lazy_count;
    float* val_lazy_freq;
    uint32_t* slot_next;
    uint8_t* slot_members;
    float* object_hotness;
    uint32_t* loop_cand_stamp;
    uint32_t* loop_cand_idx;
    uint32_t loop_stamp;
    uint32_t node_pos;
    bool has_phis;
    // The registers' holders now, each block's as it starts (once set), and each block's first record.
    // `held` has a bit for each location with a holder, and `entry_held` each block's as it starts.
    uint32_t owner[BUSTER_TIER1_SWEEP_LOCATIONS];
    uint64_t held;
    uint32_t* entry;
    uint64_t* entry_held;
    uint8_t* entry_set;
    // Each block's records, branch slots, exits and references in the body's buffer, in the order the blocks were swept:
    // [first, end).
    uint32_t* block_first;
    uint32_t* block_end;
    uint32_t* block_branches;
    uint32_t* block_exits;
    uint32_t* block_references;
    uint32_t block;
    // The registers values may take, by class, and the callee-saved ones among the general.
    uint64_t allocatable;
    uint64_t callee;
    uint64_t resident_mask;
    uint32_t used_callee;
    double callee_freq[6];
    uint32_t callee_budget;
    uint32_t slot_count;
    uint32_t temporaries;
    uint32_t outgoing_bytes;
    uint32_t call_count;
    Tier1SweepPatch* patches;
    uint32_t patch_count;
    uint32_t patch_capacity;
    // The jumps whose targets wait for the finish: each one's branch slot and its goal, a block or a stub.
    uint32_t* pending_branches;
    uint32_t* pending_goals;
    uint32_t pending;
    uint32_t* stub_first;
    uint32_t stub_count;
    uint32_t stub_capacity;
    // Each label's block or stub (BUSTER_TIER1_EMIT_CFG_STUB), and how many indirect jumps may go to it.
    uint32_t* label_goals;
    uint8_t* label_owners;
    uint32_t* exits;
    uint32_t exit_count;
    uint32_t exit_capacity;
    Tier1SelectHoles holes;
};

static uint64_t tier1_sweep_class_mask(uint32_t class)
{
    return class == BUSTER_TIER1_SWEEP_VECTOR ? UINT64_C(0xffff) << 32 : UINT64_C(0xffff);
}

// The first failure, with the line of this file that found it: the sweeps' own errors are bugs, read from a trace.
static void tier1_sweep_fail_at(Tier1Sweep* s, Tier1EmitError error, uint32_t node, uint32_t line)
{
    if (s->error == TIER1_EMIT_OK)
    {
        s->error = error;
        s->error_node = node;
        s->error_line = line;
    }
}

#define BUSTER_TIER1_SWEEP_FAIL(s, error, node) tier1_sweep_fail_at((s), (error), (node), __LINE__)

static void tier1_sweep_append(Tier1Sweep* s, X86Instruction record)
{
    if (!tier1_emit_append(&s->buffer, record))
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_MEMORY, BUSTER_IR_NONE);
    }
}

static uint32_t tier1_sweep_rpo_node(const Tier1Sweep* s, uint32_t block, uint32_t node)
{
    return s->rpo_block_start[block] + (node - s->function->block_offsets[block]);
}

static void tier1_sweep_slot_touch(Tier1Sweep* s, uint32_t slot, uint32_t lo, uint32_t hi)
{
    if (slot < s->slot_count)
    {
        if (lo < s->slot_min_pos[slot])
        {
            s->slot_min_pos[slot] = lo;
        }
        if (hi > s->slot_max_pos[slot])
        {
            s->slot_max_pos[slot] = hi;
        }
    }
}

// The last record's frame place, to patch in the finish.
static void tier1_sweep_patch(Tier1Sweep* s, uint32_t record, uint32_t kind, uint32_t index)
{
    if (s->patch_count < s->patch_capacity)
    {
        s->patches[s->patch_count] = (Tier1SweepPatch){ .record = record, .kind = kind, .index = index };
        s->patch_count += 1;
        if (kind == BUSTER_TIER1_SWEEP_PATCH_SLOT)
        {
            s->slot_hotness[index] += (float)s->frequency[s->block];
            s->slot_referenced[index] = 1u;
            tier1_sweep_slot_touch(s, index, s->node_pos, s->node_pos + 1u);
        }
        else if (kind == BUSTER_TIER1_SWEEP_PATCH_OBJECT)
        {
            s->object_hotness[index] += (float)s->frequency[s->block];
        }
    }
    else
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_MEMORY, BUSTER_IR_NONE);
    }
}

// Whether the function is in the sweeps' slice, and why not.
static Tier1SweepRefusal tier1_sweep_admit(const Tier1SelectPlan* plan, const IrCfg* cfg, const Tier1EmitOptions* options, uint32_t off, uint32_t* refusing)
{
    const IrFunction* function = plan->function;
    const uint32_t count = function->instruction_count;
    Tier1SweepRefusal refusal = TIER1_SWEEP_TAKEN;
    if (options->certify || options->sources || (options->frame_flags & BUSTER_TIER1_FRAME_PROBE_STACK) != 0 || cfg == NULL || function->block_count == 0)
    {
        refusal = TIER1_SWEEP_OPTION;
    }
    else if (count >= BUSTER_TIER1_SWEEP_OUT_BASE)
    {
        refusal = TIER1_SWEEP_SIZE;
    }
    else if (function->parameter_passed != 0 || function->result_size != 0 || function->abi_call_count != 0 || function->result_abi.callee_pop_slots != 0)
    {
        refusal = TIER1_SWEEP_RECORDS;
    }
    else if (function->variadic)
    {
        refusal = TIER1_SWEEP_VARIADIC;
    }
    else if (cfg->predecessor_offsets[1] != cfg->predecessor_offsets[0])
    {
        refusal = TIER1_SWEEP_ENTRY;
    }
    for (uint32_t slot = 0; refusal == TIER1_SWEEP_TAKEN && slot < function->slot_count; slot += 1)
    {
        const bool special = (function->slots[slot].flags & (BUSTER_IR_SLOT_REGISTER_SAVE_AREA | BUSTER_IR_SLOT_OVERFLOW_AREA)) != 0;
        refusal = special || function->slots[slot].alignment > 16 || function->slots[slot].size >= BUSTER_TIER1_SELECT_MAX_OBJECT_BYTES ? TIER1_SWEEP_FRAME : refusal;
    }
    for (uint32_t node = 0; refusal == TIER1_SWEEP_TAKEN && node < count; node += 1)
    {
        const uint32_t type = function->type[node];
        const uint32_t op = function->op[node];
        const uint32_t rule = plan->covered[node] ? TIER1_RULE_NONE : plan->patterns[node].rule;
        // A 16-byte vector where it is an aggregate's copy alone (loaded, joined by a phi, and stored), taken by default
        // unless the mask turns them off (BUSTER_TIER1_SWEEP_OFF_VECTORS).
        const bool scalar = type == IR_VOID || type == IR_I1 || type == IR_I8 || type == IR_I16 || type == IR_I32 || type == IR_I64 || type == IR_PTR || type == IR_F32 || type == IR_F64;
        bool typed = scalar || (type == IR_V4I32 && (op == IR_LOAD || op == IR_PHI) && (off & BUSTER_TIER1_SWEEP_OFF_VECTORS) == 0);
        if (plan->covered[node] == 0 && (op == IR_CALL || rule == TIER1_RULE_RETURN || rule == TIER1_RULE_FLOAT_RETURN))
        {
            for (uint32_t u = plan->effective_use_offsets[node]; u < plan->effective_use_offsets[node + 1]; u += 1)
            {
                const uint32_t value = plan->effective_use_values[u];
                typed = typed && (value >= count || function->type[value] != IR_V4I32);
            }
        }
        const bool ruled = rule <= TIER1_RULE_DIVIDE_RECIPROCAL || rule == TIER1_RULE_JUMP_INDIRECT || rule == TIER1_RULE_LIFETIME ||
                           (rule >= TIER1_RULE_FLOAT_CONSTANT && rule <= TIER1_RULE_FLOAT_RETURN) || rule == TIER1_RULE_FENCE || rule == TIER1_RULE_MULTIPLY_HIGH ||
                           rule == TIER1_RULE_INTRINSIC || rule == TIER1_RULE_ATOMIC_RMW || rule == TIER1_RULE_FLOAT_CONVERT_LOAD || rule == TIER1_RULE_FLOAT_FMA_LOAD ||
                           rule == TIER1_RULE_FLOAT_BLEND || rule == TIER1_RULE_FLOAT_BLEND_COMPARE;
        const bool operated = op != IR_SWITCH && op != IR_ALLOCA && op != IR_STACK_SAVE && op != IR_STACK_RESTORE && op != IR_VCONST && op != IR_VCMP && op != IR_VSELECT &&
                              op != IR_MASKED_LOAD && op != IR_MASKED_STORE && op != IR_COMPRESS_STORE && op != IR_GATHER && op != IR_SCATTER && op != IR_ASM_RESULT &&
                              (op != IR_CALL || (function->calls[function->b[node]].row == 0 && function->calls[function->b[node]].body == 0)) &&
                              (op != IR_PARAM || plan->covered[node] || tier1_select_entry_parameter(function, node));
        // A thread-local symbol's address is two records with a reference the kernel places (tier1_emit_cfg_kernel).
        const bool symbol = rule == TIER1_RULE_SYMBOL_ADDRESS && plan->patterns[node].immediate < options->symbol_count && options->symbol_access != NULL &&
                            options->symbol_access[plan->patterns[node].immediate] != BUSTER_TIER1_ACCESS_DIRECT && options->symbol_access[plan->patterns[node].immediate] != BUSTER_TIER1_ACCESS_GOT;
        refusal = !typed ? TIER1_SWEEP_TYPE : !ruled ? TIER1_SWEEP_RULE : !operated ? TIER1_SWEEP_OPERATION : symbol ? TIER1_SWEEP_SYMBOL : refusal;
        *refusing = refusal != TIER1_SWEEP_TAKEN ? node : *refusing;
    }
    return refusal;
}

static bool tier1_sweep_live_in(const Tier1Sweep* s, uint32_t block, uint32_t value)
{
    const uint32_t id = s->global_ids[value];
    return id != BUSTER_TIER1_SWEEP_NONE && ((s->live_in[(uint64_t)block * s->words + id / 64] >> (id % 64)) & 1) != 0;
}

// A phi's operand along the edge from `predecessor`, or BUSTER_IR_NONE for one that is no value of the plan's (an undef,
// which the plan covers: the edge moves nothing for it).
static uint32_t tier1_sweep_phi_operand(const Tier1SelectPlan* plan, uint32_t phi, uint32_t predecessor)
{
    const IrFunction* function = plan->function;
    const uint32_t first = function->a[phi];
    const uint32_t incoming = function->b[phi];
    uint32_t value = BUSTER_IR_NONE;
    for (uint32_t k = 0; k < incoming; k += 1)
    {
        value = function->extra[first + 2 * k] == predecessor ? function->extra[first + 2 * k + 1] : value;
    }
    return value < function->instruction_count && plan->covered[value] == 0 ? value : BUSTER_IR_NONE;
}

// The global values and their live-in rows: a use outside its value's block, or a phi's from another block, marks its
// block's row and every predecessor's up to the definition's. A recomputed value is none: it is in no register as a
// block starts, and its reader makes it again.
static bool tier1_sweep_global_liveness(Tier1Sweep* s)
{
    const IrFunction* function = s->function;
    const Tier1SelectPlan* plan = s->plan;
    const IrCfg* cfg = s->cfg;
    const uint32_t count = s->count;
    const uint32_t blocks = s->blocks;
    const uint32_t* instruction_blocks = cfg->instruction_blocks;
    bool ok = true;
    uint32_t globals = 0;
    memset(s->global_ids, 0xff, (uint64_t)count * 4);
    // First the values read from another block, numbered in the nodes' order.
    for (uint32_t node = 0; node < count; node += 1)
    {
        if (plan->covered[node] == 0)
        {
            const uint32_t block = instruction_blocks[node];
            if (function->op[node] == IR_PHI)
            {
                const uint32_t first = function->a[node];
                for (uint32_t k = 0; k < function->b[node]; k += 1)
                {
                    const uint32_t value = function->extra[first + 2 * k + 1];
                    const uint32_t from = function->extra[first + 2 * k];
                    if (value < count && plan->covered[value] == 0 && instruction_blocks[value] != from &&
                        ((s->flags[value] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0 || s->resident_reg[value] != UINT8_MAX))
                    {
                        s->global_ids[value] = 0;
                    }
                }
            }
            for (uint32_t u = plan->effective_use_offsets[node]; u < plan->effective_use_offsets[node + 1]; u += 1)
            {
                const uint32_t value = plan->effective_use_values[u];
                if (value < count && instruction_blocks[value] != block &&
                    ((s->flags[value] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0 || s->resident_reg[value] != UINT8_MAX))
                {
                    s->global_ids[value] = 0;
                }
            }
        }
    }
    for (uint32_t node = 0; node < count; node += 1)
    {
        if (s->global_ids[node] != BUSTER_TIER1_SWEEP_NONE)
        {
            s->global_ids[node] = globals;
            s->global_values[globals] = node;
            globals += 1;
        }
    }
    s->globals = globals;
    s->words = (globals + 63) / 64;
    const uint64_t row_words = (uint64_t)blocks * s->words;
    ok = row_words <= BUSTER_TIER1_SWEEP_MAX_ROW_WORDS;
    s->live_in = ok ? ir_allocate(s->scratch, row_words + 1, 8, &ok) : NULL;
    s->live = ok ? ir_allocate(s->scratch, (uint64_t)s->words + 1, 8, &ok) : NULL;
    s->stored_in = ok ? ir_allocate(s->scratch, row_words + 1, 8, &ok) : NULL;
    s->stored = ok ? ir_allocate(s->scratch, (uint64_t)s->words + 1, 8, &ok) : NULL;
    s->always = ok ? ir_allocate(s->scratch, (uint64_t)s->words + 1, 8, &ok) : NULL;
    uint32_t* stack = ok ? ir_allocate(s->scratch, (uint64_t)cfg->edge_count + blocks + 1, 4, &ok) : NULL;
    if (ok)
    {
        for (uint32_t g = 0; g < globals; g += 1)
        {
            const uint32_t v = s->global_values[g];
            if ((s->flags[v] & BUSTER_TIER1_SWEEP_RECOMPUTED) != 0)
            {
                s->always[g / 64] |= UINT64_C(1) << (g % 64);
            }
        }
        for (uint32_t node = 0; node < count; node += 1)
        {
            if (plan->covered[node] == 0)
            {
                const bool phi = function->op[node] == IR_PHI;
                const uint32_t uses = phi ? function->b[node] : plan->effective_use_offsets[node + 1] - plan->effective_use_offsets[node];
                for (uint32_t k = 0; k < uses; k += 1)
                {
                    const uint32_t value = phi ? function->extra[function->a[node] + 2 * k + 1] : plan->effective_use_values[plan->effective_use_offsets[node] + k];
                    const uint32_t reader = phi ? function->extra[function->a[node] + 2 * k] : instruction_blocks[node];
                    const uint32_t id = value < count ? s->global_ids[value] : BUSTER_TIER1_SWEEP_NONE;
                    const uint32_t home = value < count ? instruction_blocks[value] : 0;
                    uint32_t depth = 0;
                    if (id != BUSTER_TIER1_SWEEP_NONE && reader != home && reader < blocks)
                    {
                        stack[depth++] = reader;
                    }
                    while (depth != 0)
                    {
                        const uint32_t block = stack[--depth];
                        uint64_t* word = &s->live_in[(uint64_t)block * s->words + id / 64];
                        const uint64_t bit = UINT64_C(1) << (id % 64);
                        if ((*word & bit) == 0)
                        {
                            *word |= bit;
                            for (uint32_t p = cfg->predecessor_offsets[block]; p < cfg->predecessor_offsets[block + 1]; p += 1)
                            {
                                const uint32_t predecessor = cfg->predecessors[p];
                                if (predecessor != home)
                                {
                                    stack[depth++] = predecessor;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return ok;
}

// Marks up to three loop-invariant SYMBOL_ADDRESS recomputable values frequently read inside loops to stay resident
// in {r8, r9, r10}, provided no two multi-edge indirect jumps share labels.
static void tier1_sweep_mark_resident(Tier1Sweep* s)
{
    const IrFunction* function = s->function;
    const Tier1SelectPlan* plan = s->plan;
    const IrCfg* cfg = s->cfg;
    const uint32_t count = s->count;
    const uint32_t blocks = s->blocks;
    const uint64_t mark = s->scratch->length;
    bool ok = true;
    bool shared_labels = false;
    uint8_t* label_seen = function->label_count != 0 ? ir_allocate(s->scratch, (uint64_t)function->label_count + 1, 1, &ok) : NULL;
    for (uint32_t b = 0; ok && !shared_labels && b < blocks; b += 1)
    {
        const uint32_t end = function->block_offsets[b + 1];
        if (end > function->block_offsets[b] && function->op[end - 1] == IR_BR_INDIRECT &&
            cfg->successor_offsets[b + 1] - cfg->successor_offsets[b] > 1u)
        {
            const uint32_t node = end - 1;
            const bool list = function->b[node] != BUSTER_IR_NONE;
            const uint32_t listed = list ? function->c[node] : function->label_count;
            for (uint32_t i = 0; !shared_labels && i < listed; i += 1)
            {
                const uint32_t label = list ? function->extra[function->b[node] + i] : i;
                if (label < function->label_count && label_seen != NULL)
                {
                    if (label_seen[label] != 0u)
                    {
                        shared_labels = true;
                    }
                    else
                    {
                        label_seen[label] = 1u;
                    }
                }
            }
        }
    }
    if (ok && !shared_labels)
    {
        uint8_t* is_phi_op = ir_allocate(s->scratch, (uint64_t)count + 1, 1, &ok);
        uint32_t* block_hits = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
        uint32_t* last_blk = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
        if (ok)
        {
            for (uint32_t node = 0; node < count; node += 1)
            {
                if (plan->covered[node] == 0 && function->op[node] == IR_PHI)
                {
                    const uint32_t first = function->a[node];
                    const uint32_t incoming = function->b[node];
                    for (uint32_t k = 0; k < incoming; k += 1)
                    {
                        const uint32_t val = function->extra[first + 2 * k + 1];
                        if (val < count)
                        {
                            is_phi_op[val] = 1u;
                        }
                    }
                }
            }
            for (uint32_t b = 0; b < blocks; b += 1)
            {
                if (s->loop_depth[b] != 0u)
                {
                    const uint32_t first = function->block_offsets[b];
                    const uint32_t end = function->block_offsets[b + 1];
                    for (uint32_t node = first; node < end; node += 1)
                    {
                        if (plan->covered[node] == 0 && function->op[node] != IR_PHI)
                        {
                            for (uint32_t u = plan->effective_use_offsets[node]; u < plan->effective_use_offsets[node + 1]; u += 1)
                            {
                                const uint32_t v = plan->effective_use_values[u];
                                if (v < count && (s->flags[v] & (BUSTER_TIER1_SWEEP_RECOMPUTED | BUSTER_TIER1_SWEEP_FLOAT)) == BUSTER_TIER1_SWEEP_RECOMPUTED &&
                                    is_phi_op[v] == 0u && plan->patterns[v].rule == TIER1_RULE_SYMBOL_ADDRESS &&
                                    s->loop_depth[cfg->instruction_blocks[v]] < s->loop_depth[b] && last_blk[v] != b + 1u)
                                {
                                    last_blk[v] = b + 1u;
                                    block_hits[v] += 1u;
                                }
                            }
                        }
                    }
                }
            }
            for (uint32_t pick = 0; pick < 3u; pick += 1)
            {
                uint32_t best = BUSTER_TIER1_SWEEP_NONE;
                uint32_t best_hits = 3u;
                for (uint32_t v = 0; v < count; v += 1)
                {
                    if (s->resident_reg[v] == UINT8_MAX && block_hits[v] > best_hits)
                    {
                        best = v;
                        best_hits = block_hits[v];
                    }
                }
                if (best != BUSTER_TIER1_SWEEP_NONE)
                {
                    s->resident_reg[best] = BUSTER_TIER1_SWEEP_RESIDENT_CAND;
                }
            }
        }
    }
    arena_pop_to(s->scratch, mark);
}

// A recomputed value's link to the value it is computed from, or BUSTER_IR_NONE: a copy's operand, or an address's base
// under a constant displacement (tier1_emit_cfg_recipes' chains).
static uint32_t tier1_sweep_link(const Tier1SelectPlan* plan, uint32_t node)
{
    const Tier1SelectPattern* pattern = &plan->patterns[node];
    const bool single = plan->effective_use_offsets[node + 1] - plan->effective_use_offsets[node] == 1;
    const bool copy = pattern->rule == TIER1_RULE_COPY;
    const bool offset = pattern->rule == TIER1_RULE_ADDRESS && pattern->values[1] == BUSTER_IR_NONE && pattern->stack_object == BUSTER_IR_NONE;
    const uint32_t next = plan->covered[node] == 0 && single && (copy || offset) ? pattern->values[0] : BUSTER_IR_NONE;
    return next < plan->function->instruction_count && plan->covered[next] == 0 ? next : BUSTER_IR_NONE;
}

// Whether node `node` is recomputed where it is read instead of kept: a constant, a symbol's address or a frame
// object's (each a rule that reads no value and no memory), or a chain of at most BUSTER_TIER1_SWEEP_CHAIN links to one.
static bool tier1_sweep_recomputable(const Tier1SelectPlan* plan, uint32_t node)
{
    uint32_t root = node;
    for (uint32_t depth = 0; depth < BUSTER_TIER1_SWEEP_CHAIN && tier1_sweep_link(plan, root) != BUSTER_IR_NONE; depth += 1)
    {
        root = tier1_sweep_link(plan, root);
    }
    const uint32_t rule = plan->covered[root] ? TIER1_RULE_NONE : plan->patterns[root].rule;
    const bool leaf = plan->effective_use_offsets[root + 1] == plan->effective_use_offsets[root];
    return leaf && (rule == TIER1_RULE_CONSTANT || rule == TIER1_RULE_FLOAT_CONSTANT || rule == TIER1_RULE_STACK_ADDRESS || rule == TIER1_RULE_SYMBOL_ADDRESS || rule == TIER1_RULE_ADDRESS);
}

// The blocks' order and their frequencies, from the CFG alone. The order is a reverse postorder, so that each block but
// a loop's header starts after every predecessor, a block's fall-through successor visited last so that it follows it;
// the blocks nothing reaches come after, in the layout's order (`visited` is 0 for them). An edge to a block at its own
// place in the order or before it is a retreating one, and its target a header, whose loop reaches the last of them; a
// loop that starts inside another makes it reach as far (`loop_end`, by header: its last place plus one).
static bool tier1_sweep_order(Tier1Sweep* s)
{
    const IrCfg* cfg = s->cfg;
    const uint32_t blocks = s->blocks;
    bool ok = true;
    s->order = ir_allocate(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    s->visited = ir_allocate(s->scratch, (uint64_t)blocks + 1, 1, &ok);
    s->frequency = ir_allocate(s->scratch, (uint64_t)blocks + 1, sizeof(double), &ok);
    s->base_flow = ir_allocate(s->scratch, (uint64_t)blocks + 1, sizeof(double), &ok);
    s->loop_end = ir_allocate(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    s->place = ir_allocate(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    s->rpo_block_start = ir_allocate_written(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    s->loop_depth = ir_allocate(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    s->block_exits_func = ir_allocate(s->scratch, (uint64_t)blocks + 1, 1, &ok);
    s->has_loops = false;
    uint32_t* stack = ir_allocate(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    uint32_t* cursors = ir_allocate(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    uint32_t* last = ir_allocate(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    uint32_t* opened = ir_allocate(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    uint32_t ordered = blocks;
    if (ok)
    {
        uint32_t* order = s->order;
        uint8_t* visited = s->visited;
        uint32_t depth = 1;
        stack[0] = 0;
        visited[0] = 1;
        while (depth != 0)
        {
            const uint32_t block = stack[depth - 1];
            const uint32_t e_first = cfg->successor_offsets[block];
            const uint32_t edges = cfg->successor_offsets[block + 1] - e_first;
            // Its successors but the last-visited bypass/next block, then that block where it is one.
            uint32_t last_dfs = block + 1;
            if (edges == 2u)
            {
                const uint32_t s0 = cfg->successors[e_first];
                const uint32_t s1 = cfg->successors[e_first + 1];
                if (s0 == block + 1 || s1 == block + 1)
                {
                    const uint32_t ft = block + 1;
                    const uint32_t oth = s0 == ft ? s1 : s0;
                    const uint32_t ft_succs = cfg->successor_offsets[ft + 1] - cfg->successor_offsets[ft];
                    const uint32_t oth_succs = oth < blocks ? cfg->successor_offsets[oth + 1] - cfg->successor_offsets[oth] : 0u;
                    if (ft_succs == 0u && s->block_calls[ft] != 0 && oth < blocks && oth != block && visited[oth] == 0 && oth_succs != 0u)
                    {
                        last_dfs = oth;
                    }
                    else if (oth < blocks && s->block_calls[oth] == 0 &&
                             cfg->predecessor_offsets[oth + 1] - cfg->predecessor_offsets[oth] == 1u &&
                             oth_succs == 1u)
                    {
                        const uint32_t j = cfg->successors[cfg->successor_offsets[oth]];
                        if (j < blocks && j != oth && j != block &&
                            cfg->predecessor_offsets[j + 1] - cfg->predecessor_offsets[j] > 1u)
                        {
                            if (!(s->block_calls[ft] == 0 && ft_succs == 1u && cfg->successors[cfg->successor_offsets[ft]] == j))
                            {
                                last_dfs = oth;
                            }
                        }
                    }
                }
            }
            uint32_t next = BUSTER_TIER1_SWEEP_NONE;
            while (next == BUSTER_TIER1_SWEEP_NONE && cursors[block] <= edges)
            {
                const uint32_t k = cursors[block];
                cursors[block] += 1;
                uint32_t candidate = BUSTER_TIER1_SWEEP_NONE;
                if (k < edges)
                {
                    candidate = cfg->successors[e_first + k] != last_dfs ? cfg->successors[e_first + k] : BUSTER_TIER1_SWEEP_NONE;
                }
                else
                {
                    for (uint32_t e = 0; e < edges; e += 1)
                    {
                        candidate = cfg->successors[e_first + e] == last_dfs ? last_dfs : candidate;
                    }
                }
                next = candidate != BUSTER_TIER1_SWEEP_NONE && visited[candidate] == 0 ? candidate : BUSTER_TIER1_SWEEP_NONE;
            }
            if (next != BUSTER_TIER1_SWEEP_NONE)
            {
                visited[next] = 1;
                stack[depth] = next;
                depth += 1;
            }
            else
            {
                ordered -= 1;
                order[ordered] = block;
                depth -= 1;
            }
        }
        uint32_t* places = s->place;
        uint32_t cursor = 0;
        for (uint32_t k = ordered; k < blocks; k += 1)
        {
            const uint32_t b = order[k];
            places[b] = k;
            s->rpo_block_start[b] = cursor;
            cursor += s->function->block_offsets[b + 1] - s->function->block_offsets[b];
        }
        for (uint32_t b = 0; b < blocks; b += 1)
        {
            if (visited[b] == 0)
            {
                s->rpo_block_start[b] = cursor;
                cursor += s->function->block_offsets[b + 1] - s->function->block_offsets[b];
            }
        }
        // Blocks that reach only function exits along forward edges (no loops, no back edges).
        for (uint32_t k = blocks; k > ordered; k -= 1)
        {
            const uint32_t b = order[k - 1];
            const uint32_t e_first = cfg->successor_offsets[b];
            const uint32_t e_end = cfg->successor_offsets[b + 1];
            bool exits = true;
            for (uint32_t e = e_first; exits && e < e_end; e += 1)
            {
                const uint32_t succ = cfg->successors[e];
                exits = places[succ] > k - 1 && s->block_exits_func[succ] != 0;
            }
            s->block_exits_func[b] = exits ? 1u : 0u;
        }
        s->frequency[0] = 1.0;
        for (uint32_t k = ordered; k < blocks; k += 1)
        {
            const uint32_t b = order[k];
            const uint32_t e_first = cfg->successor_offsets[b];
            const uint32_t e_end = cfg->successor_offsets[b + 1];
            uint32_t forward = 0;
            for (uint32_t e = e_first; e < e_end; e += 1)
            {
                const uint32_t succ = cfg->successors[e];
                const uint32_t place = places[succ];
                last[place] = place <= k && k + 1 > last[place] ? k + 1 : last[place];
                forward += place > k ? 1u : 0u;
            }
            if (forward != 0)
            {
                const double share = s->frequency[b] / (double)forward;
                for (uint32_t e = e_first; e < e_end; e += 1)
                {
                    const uint32_t succ = cfg->successors[e];
                    s->frequency[succ] += places[succ] > k ? share : 0.0;
                }
            }
        }
        for (uint32_t k = ordered; k < blocks; k += 1)
        {
            s->base_flow[order[k]] = s->frequency[order[k]];
        }
        // The loops open at each place: `stack` has their ends and `opened` their headers' places.
        uint32_t open = 0;
        for (uint32_t k = ordered; k <= blocks; k += 1)
        {
            while (open != 0 && (k == blocks || stack[open - 1] < k))
            {
                s->loop_end[order[opened[open - 1]]] = stack[open - 1] + 1;
                s->has_loops = true;
                open -= 1;
            }
            if (k < blocks)
            {
                if (last[k] != 0)
                {
                    const uint32_t end = last[k] - 1;
                    for (uint32_t outer = open; outer > 0 && stack[outer - 1] < end; outer -= 1)
                    {
                        stack[outer - 1] = end;
                    }
                    stack[open] = end;
                    opened[open] = k;
                    open += 1;
                }
                const uint32_t depth_here = open < BUSTER_TIER1_SWEEP_LOOP_DEPTH ? open : BUSTER_TIER1_SWEEP_LOOP_DEPTH;
                s->loop_depth[order[k]] = depth_here;
                s->frequency[order[k]] *= (double)(UINT64_C(1) << (BUSTER_TIER1_SWEEP_LOOP_TURNS_SHIFT * depth_here));
            }
        }
    }
    s->ordered = ordered;
    return ok;
}

// Whether every non-cold forward RPO predecessor of `target` other than `cur` has already been placed; when
// `require_cold_pred` is set, also requires at least one predecessor of `target` to be deferred as cold.
static bool tier1_sweep_layout_ready(const Tier1Sweep* s, const uint8_t* placed, const uint8_t* cold, uint32_t cur, uint32_t target, bool require_cold_pred)
{
    const IrCfg* cfg = s->cfg;
    const uint32_t p_first = cfg->predecessor_offsets[target];
    const uint32_t p_end = cfg->predecessor_offsets[target + 1];
    bool ready = true;
    bool has_cold_pred = false;
    for (uint32_t p = p_first; ready && p < p_end; p += 1)
    {
        const uint32_t pred = cfg->predecessors[p];
        if (cold[pred] != 0)
        {
            has_cold_pred = true;
        }
        else if (pred != cur && placed[pred] == 0 && s->visited[pred] != 0 && s->visited[target] != 0 && s->place[pred] < s->place[target])
        {
            ready = false;
        }
    }
    return ready && (!require_cold_pred || has_cold_pred);
}

// Whether `b` ends in a multi-target indirect jump (computed goto or jump-table dispatch) or jumps directly to one.
static bool tier1_sweep_leads_to_dispatch(const Tier1Sweep* s, uint32_t b)
{
    const IrFunction* function = s->function;
    const IrCfg* cfg = s->cfg;
    bool dispatch = false;
    if (b < s->blocks)
    {
        const uint32_t b_first = cfg->successor_offsets[b];
        const uint32_t b_edges = cfg->successor_offsets[b + 1] - b_first;
        const uint32_t b_end = function->block_offsets[b + 1];
        if (b_edges > 1u && b_end > function->block_offsets[b] && function->op[b_end - 1] == IR_BR_INDIRECT)
        {
            dispatch = true;
        }
        else if (b_edges == 1u)
        {
            const uint32_t su = cfg->successors[b_first];
            if (su < s->blocks)
            {
                const uint32_t su_end = function->block_offsets[su + 1];
                const uint32_t su_edges = cfg->successor_offsets[su + 1] - cfg->successor_offsets[su];
                dispatch = su_edges > 1u && su_end > function->block_offsets[su] && function->op[su_end - 1] == IR_BR_INDIRECT;
            }
        }
    }
    return dispatch;
}

// The final emission order (layout, layout_pos), separate from RPO sweep order: chain entry blocks (0 -> retry),
// natural fallthroughs and ready joins while deferring cold call-and-exit blocks and calling guards before dispatch.
static bool tier1_sweep_layout(Tier1Sweep* s)
{
    const IrCfg* cfg = s->cfg;
    const uint32_t blocks = s->blocks;
    bool ok = true;
    s->layout = ir_allocate_written(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    s->layout_pos = ir_allocate_written(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    uint8_t* placed = ir_allocate(s->scratch, (uint64_t)blocks + 1, 1, &ok);
    uint8_t* cold = ir_allocate(s->scratch, (uint64_t)blocks + 1, 1, &ok);
    if (ok)
    {
        for (uint32_t b = 1; b < blocks; b += 1)
        {
            const uint32_t edges = cfg->successor_offsets[b + 1] - cfg->successor_offsets[b];
            cold[b] = edges == 0u && s->block_calls[b] != 0 ? 1u : 0u;
        }
        for (uint32_t pk = s->ordered; pk < blocks; pk += 1)
        {
            const uint32_t p = s->order[pk];
            const uint32_t p_first = cfg->successor_offsets[p];
            const uint32_t p_edges = cfg->successor_offsets[p + 1] - p_first;
            if (cold[p] == 0 && p_edges == 2u)
            {
                const uint32_t s0 = cfg->successors[p_first];
                const uint32_t s1 = cfg->successors[p_first + 1];
                if (s0 != s1 && s0 < blocks && s1 < blocks && s->visited[s0] != 0 && s->visited[s1] != 0)
                {
                    for (uint32_t side = 0; side < 2u; side += 1)
                    {
                        const uint32_t entry = side == 0u ? s0 : s1;
                        const uint32_t other = side == 0u ? s1 : s0;
                        const uint32_t e_preds = cfg->predecessor_offsets[entry + 1] - cfg->predecessor_offsets[entry];
                        const uint32_t ee_first = cfg->successor_offsets[entry];
                        const uint32_t ee_edges = cfg->successor_offsets[entry + 1] - ee_first;
                        if (entry != 0u && cold[entry] == 0 && s->block_calls[entry] != 0 && ee_edges == 1u)
                        {
                            const uint32_t esucc = cfg->successors[ee_first];
                            if (esucc < blocks && s->visited[esucc] != 0 && s->place[esucc] > s->place[entry])
                            {
                                const uint32_t o_first = cfg->successor_offsets[other];
                                const uint32_t o_edges = cfg->successor_offsets[other + 1] - o_first;
                                const uint32_t o_preds = cfg->predecessor_offsets[other + 1] - cfg->predecessor_offsets[other];
                                const uint32_t esucc_edges = cfg->successor_offsets[esucc + 1] - cfg->successor_offsets[esucc];
                                const uint32_t esucc_preds = cfg->predecessor_offsets[esucc + 1] - cfg->predecessor_offsets[esucc];
                                const bool fast_diamond = e_preds == 1u && esucc != other && esucc_edges > 0u && esucc_preds == 2u && s->block_calls[other] == 0 &&
                                                          o_preds == 1u && o_edges == 1u && cfg->successors[o_first] == esucc;
                                bool shared_dispatch_guard = esucc == other && e_preds >= 1u && e_preds <= 4u && s->block_calls[other] == 0 &&
                                                             tier1_sweep_leads_to_dispatch(s, other);
                                if (shared_dispatch_guard && e_preds > 1u)
                                {
                                    const uint32_t ep_first = cfg->predecessor_offsets[entry];
                                    const uint32_t ep_end = cfg->predecessor_offsets[entry + 1];
                                    for (uint32_t pi = ep_first; shared_dispatch_guard && pi < ep_end; pi += 1)
                                    {
                                        const uint32_t pr = cfg->predecessors[pi];
                                        const uint32_t pf = cfg->successor_offsets[pr];
                                        const uint32_t pe = cfg->successor_offsets[pr + 1] - pf;
                                        shared_dispatch_guard = pe == 2u &&
                                                                ((cfg->successors[pf] == entry && cfg->successors[pf + 1] == other) ||
                                                                 (cfg->successors[pf] == other && cfg->successors[pf + 1] == entry));
                                    }
                                }
                                const bool two_step_dispatch = e_preds == 1u && esucc == other && o_preds == 2u && s->block_calls[other] == 0 &&
                                                               o_edges == 2u && (tier1_sweep_leads_to_dispatch(s, cfg->successors[o_first]) ||
                                                                                 tier1_sweep_leads_to_dispatch(s, cfg->successors[o_first + 1]));
                                if (fast_diamond || shared_dispatch_guard || two_step_dispatch)
                                {
                                    cold[entry] = 1u;
                                }
                            }
                        }
                    }
                }
            }
        }
        uint32_t out = 0;
        for (uint32_t ir = 0; ir < blocks; ir += 1)
        {
            if (placed[ir] == 0 && cold[ir] == 0)
            {
                uint32_t cur = ir;
                while (cur != BUSTER_TIER1_SWEEP_NONE)
                {
                    placed[cur] = 1u;
                    s->layout_pos[cur] = out;
                    s->layout[out] = cur;
                    out += 1;
                    const uint32_t e_first = cfg->successor_offsets[cur];
                    const uint32_t edges = cfg->successor_offsets[cur + 1] - e_first;
                    uint32_t next = BUSTER_TIER1_SWEEP_NONE;
                    if (edges == 1u)
                    {
                        const uint32_t succ = cfg->successors[e_first];
                        if (succ < blocks && placed[succ] == 0 && cold[succ] == 0 &&
                            (cur == 0u || succ == cur + 1u || tier1_sweep_layout_ready(s, placed, cold, cur, succ, true)))
                        {
                            next = succ;
                        }
                    }
                    else if (edges == 2u)
                    {
                        const uint32_t s0 = cfg->successors[e_first];
                        const uint32_t s1 = cfg->successors[e_first + 1];
                        const bool s0_ok = s0 < blocks && placed[s0] == 0 && cold[s0] == 0;
                        const bool s1_ok = s1 < blocks && placed[s1] == 0 && cold[s1] == 0;
                        if (s0 == cur + 1u && s0_ok)
                        {
                            next = s0;
                        }
                        else if (s1 == cur + 1u && s1_ok)
                        {
                            next = s1;
                        }
                        else if (s1_ok && s0 < blocks && cold[s0] != 0 && tier1_sweep_layout_ready(s, placed, cold, cur, s1, false))
                        {
                            next = s1;
                        }
                        else if (s0_ok && s1 < blocks && cold[s1] != 0 && tier1_sweep_layout_ready(s, placed, cold, cur, s0, false))
                        {
                            next = s0;
                        }
                    }
                    cur = next;
                }
            }
        }
        for (uint32_t ir = 0; ir < blocks; ir += 1)
        {
            if (placed[ir] == 0)
            {
                s->layout_pos[ir] = out;
                s->layout[out] = ir;
                out += 1;
            }
        }
    }
    return ok;
}

// The loops that call on most of their turns (Tier1Sweep.loop_calls), once the backward pass knows the blocks with
// calls: `calling[k]` is the frequency of those before place k.
static bool tier1_sweep_loops(Tier1Sweep* s)
{
    const uint32_t blocks = s->blocks;
    bool ok = true;
    s->loop_calls = ir_allocate(s->scratch, (uint64_t)blocks + 1, 1, &ok);
    if (ok && s->has_loops)
    {
        double* calling = ir_allocate(s->scratch, (uint64_t)blocks + 2, sizeof(double), &ok);
        for (uint32_t k = s->ordered; ok && k < blocks; k += 1)
        {
            const uint32_t block = s->order[k];
            calling[k + 1] = calling[k] + (s->block_calls[block] != 0 ? s->frequency[block] : 0.0);
        }
        for (uint32_t k = s->ordered; ok && k < blocks; k += 1)
        {
            const uint32_t block = s->order[k];
            const uint32_t end = s->loop_end[block];
            s->loop_calls[block] = end != 0 && calling[end] - calling[k] >= 0.5 * s->frequency[block];
        }
    }
    return ok;
}

static uint32_t tier1_sweep_out_distance(const Tier1Sweep* s, uint32_t block, uint32_t value)
{
    uint32_t result = BUSTER_TIER1_SWEEP_FAR;
    if ((s->off & BUSTER_TIER1_SWEEP_OFF_WEIGHTED_NEXT) == 0)
    {
        const uint32_t e_first = s->cfg->successor_offsets[block];
        const uint32_t e_end = s->cfg->successor_offsets[block + 1];
        const uint32_t edges = e_end - e_first;
        if (edges > 8u)
        {
            result = BUSTER_TIER1_SWEEP_OUT_BASE + 0x00100000u;
        }
        else
        {
            for (uint32_t e = e_first; e < e_end; e += 1)
            {
                const uint32_t successor = s->cfg->successors[e];
                if (tier1_sweep_live_in(s, successor, value))
                {
                    uint32_t delta = s->loop_depth[block] > s->loop_depth[successor] ? s->loop_depth[block] - s->loop_depth[successor] : 0u;
                    delta = delta > 16u ? 16u : delta;
                    const uint32_t cold = edges > 1u && s->block_exits_func[successor] != 0 && s->block_exits_func[block] == 0 ? 1u : 0u;
                    const uint32_t dist = BUSTER_TIER1_SWEEP_OUT_BASE + delta * BUSTER_TIER1_SWEEP_LOOP_EXIT_PENALTY + cold * BUSTER_TIER1_SWEEP_COLD_PENALTY + 0x00100000u;
                    if (dist < result)
                    {
                        result = dist;
                    }
                }
            }
        }
    }
    return result;
}

static void tier1_sweep_liveness_block(Tier1Sweep* s, uint32_t block, uint32_t* listed, uint32_t* seen, uint32_t* first_calls, uint32_t* last_use,
                                       uint32_t* read, uint32_t* touched, uint8_t* block_scanned, uint16_t* block_read_count, uint32_t* read_stamp)
{
    const IrFunction* function = s->function;
    const Tier1SelectPlan* plan = s->plan;
    const IrCfg* cfg = s->cfg;
    const uint32_t count = s->count;
    const uint32_t words = s->words;
    const uint32_t* instruction_blocks = cfg->instruction_blocks;
    const uint32_t stamp = block + 1;
    const uint32_t first = function->block_offsets[block];
    const uint32_t end = function->block_offsets[block + 1];
    const uint32_t rpo_first = s->rpo_block_start[block];
    const uint32_t rpo_end = rpo_first + (end - first);
    const uint32_t e_first = cfg->successor_offsets[block];
    const uint32_t e_end = cfg->successor_offsets[block + 1];
    const uint32_t edges = e_end - e_first;
    uint32_t calls_below = 0;
    uint32_t max_call_live = 0u;
    uint32_t touched_count = 0;
    uint32_t live_count[2] = { 0u, 0u };
    uint32_t next_shift = BUSTER_TIER1_SWEEP_DEAD;
    uint32_t next_div = BUSTER_TIER1_SWEEP_DEAD;
    memset(s->live, 0, ((uint64_t)words + 1) * 8);
    for (uint32_t e = e_first; e < e_end; e += 1)
    {
        const uint32_t successor = cfg->successors[e];
        const uint64_t* row = &s->live_in[(uint64_t)successor * words];
        for (uint32_t w = 0; w < words; w += 1)
        {
            s->live[w] |= row[w];
        }
    }
    const bool weighted = (s->off & BUSTER_TIER1_SWEEP_OFF_WEIGHTED_NEXT) == 0;
    uint32_t edge_base[8] = { 0u };
    bool same_edge_base = true;
    if (weighted && edges > 0u && edges <= 8u)
    {
        for (uint32_t e = 0; e < edges; e += 1)
        {
            const uint32_t successor = cfg->successors[e_first + e];
            uint32_t delta = s->loop_depth[block] > s->loop_depth[successor] ? s->loop_depth[block] - s->loop_depth[successor] : 0u;
            delta = delta > 16u ? 16u : delta;
            const uint32_t cold = edges > 1u && s->block_exits_func[successor] != 0 && s->block_exits_func[block] == 0 ? 1u : 0u;
            edge_base[e] = BUSTER_TIER1_SWEEP_OUT_BASE + delta * BUSTER_TIER1_SWEEP_LOOP_EXIT_PENALTY + cold * BUSTER_TIER1_SWEEP_COLD_PENALTY;
            if (e != 0u && edge_base[e] != edge_base[0])
            {
                same_edge_base = false;
            }
        }
    }
    const uint32_t init_dist = !weighted ? BUSTER_TIER1_SWEEP_FAR :
                               (edges > 0u && edges <= 8u && same_edge_base) ? edge_base[0] + 0x00100000u :
                               edges > 8u ? BUSTER_TIER1_SWEEP_OUT_BASE + 0x00100000u : BUSTER_TIER1_SWEEP_FAR;
    for (uint32_t w = 0; w < words; w += 1)
    {
        for (uint64_t left = s->live[w]; left != 0; left &= left - 1)
        {
            const uint32_t value = s->global_values[w * 64 + (uint32_t)__builtin_ctzll(left)];
            seen[value] = stamp;
            first_calls[value] = 0;
            last_use[value] = end;
            s->next_use[value] = init_dist;
            if (instruction_blocks[value] != block && 2u * rpo_first < s->val_min_pos[value])
            {
                s->val_min_pos[value] = 2u * rpo_first;
            }
            if (2u * rpo_end > s->val_max_pos[value])
            {
                s->val_max_pos[value] = 2u * rpo_end;
            }
            if ((s->flags[value] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0)
            {
                live_count[(s->flags[value] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL] += 1u;
            }
        }
    }
    if (weighted && edges <= 8u)
    {
        for (uint32_t e = 0; e < edges; e += 1)
        {
            const uint32_t successor = cfg->successors[e_first + e];
            const uint32_t base = edge_base[e];
            if (block_scanned[successor] != 0)
            {
                const bool single_pred = cfg->predecessor_offsets[successor + 1] - cfg->predecessor_offsets[successor] == 1u;
                for (uint32_t t = s->first_offsets[2 * successor]; t < s->first_offsets[2 * successor + 1]; t += 1)
                {
                    const uint32_t value = s->first_values[t];
                    if (seen[value] == stamp)
                    {
                        const uint32_t pos = s->first_positions[t];
                        uint32_t off_in = pos < BUSTER_TIER1_SWEEP_OUT_BASE && pos >= function->block_offsets[successor] ? pos - function->block_offsets[successor] : 0x000fffffu;
                        off_in = off_in > 0x000fffffu ? 0x000fffffu : off_in;
                        const uint32_t d = base + off_in;
                        if (d < s->next_use[value])
                        {
                            s->next_use[value] = d;
                            if (single_pred && s->hint_at[value] == pos && s->hint[value] < BUSTER_TIER1_SWEEP_LOCATIONS)
                            {
                                s->hint_at[value] = d;
                            }
                        }
                    }
                }
            }
            if (!same_edge_base)
            {
                const uint64_t* row = &s->live_in[(uint64_t)successor * words];
                for (uint32_t w = 0; w < words; w += 1)
                {
                    for (uint64_t left = row[w]; left != 0; left &= left - 1)
                    {
                        const uint32_t value = s->global_values[w * 64 + (uint32_t)__builtin_ctzll(left)];
                        const uint32_t d = base + 0x00100000u;
                        if (d < s->next_use[value])
                        {
                            s->next_use[value] = d;
                        }
                    }
                }
            }
        }
    }
    // A successor's phi reads its operand at this block's end.
    for (uint32_t e = e_first; e < e_end; e += 1)
    {
        const uint32_t successor = cfg->successors[e];
        uint32_t delta = s->loop_depth[block] > s->loop_depth[successor] ? s->loop_depth[block] - s->loop_depth[successor] : 0u;
        delta = delta > 16u ? 16u : delta;
        const uint32_t cold = edges > 1u && s->block_exits_func[successor] != 0 && s->block_exits_func[block] == 0 ? 1u : 0u;
        const uint32_t phi_pos = weighted && (delta > 0u || cold != 0u)
                                 ? BUSTER_TIER1_SWEEP_OUT_BASE + delta * BUSTER_TIER1_SWEEP_LOOP_EXIT_PENALTY + cold * BUSTER_TIER1_SWEEP_COLD_PENALTY
                                 : end;
        for (uint32_t phi = function->block_offsets[successor]; phi < function->block_offsets[successor + 1] && function->op[phi] == IR_PHI; phi += 1)
        {
            const uint32_t value = plan->covered[phi] == 0 ? tier1_sweep_phi_operand(s->plan, phi, block) : BUSTER_IR_NONE;
            if (value < count)
            {
                if (seen[value] != stamp)
                {
                    seen[value] = stamp;
                    first_calls[value] = 0;
                    last_use[value] = end;
                    s->next_use[value] = phi_pos;
                    if ((s->flags[value] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0)
                    {
                        live_count[(s->flags[value] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL] += 1u;
                    }
                }
                else if (phi_pos < s->next_use[value])
                {
                    s->next_use[value] = phi_pos;
                }
                if (instruction_blocks[value] != block && 2u * rpo_first < s->val_min_pos[value])
                {
                    s->val_min_pos[value] = 2u * rpo_first;
                }
                if (2u * rpo_end > s->val_max_pos[value])
                {
                    s->val_max_pos[value] = 2u * rpo_end;
                }
                s->weight[value] += (float)s->frequency[block];
                if (s->static_reads[value] < UINT16_MAX)
                {
                    s->static_reads[value] += 1u;
                }
                if (s->phi_of[value] == BUSTER_TIER1_SWEEP_NONE || (float)s->frequency[block] > s->phi_of_freq[value])
                {
                    s->phi_of[value] = phi;
                    s->phi_of_freq[value] = (float)s->frequency[block];
                }
                if (read_stamp[value] != stamp)
                {
                    read_stamp[value] = stamp;
                    block_read_count[value] = 0;
                }
                if (block_read_count[value] < UINT16_MAX)
                {
                    block_read_count[value] += 1u;
                }
                if (instruction_blocks[value] == block)
                {
                    if (s->def_local_reads[value] < UINT16_MAX)
                    {
                        s->def_local_reads[value] += 1u;
                    }
                }
                else if (read[value] != stamp)
                {
                    read[value] = stamp;
                    if ((s->flags[value] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0 || s->resident_reg[value] != UINT8_MAX)
                    {
                        touched[touched_count++] = value;
                    }
                }
            }
        }
    }
    uint32_t peak[2] = { live_count[0], live_count[1] };
    for (uint32_t k = end; k > first; k -= 1)
    {
        const uint32_t node = k - 1;
        const uint32_t rpo_node = rpo_first + (node - first);
        if (plan->covered[node] == 0)
        {
            if (live_count[0] > peak[0])
            {
                peak[0] = live_count[0];
            }
            if (live_count[1] > peak[1])
            {
                peak[1] = live_count[1];
            }
            const Tier1SelectPattern* pattern = &plan->patterns[node];
            const bool calls = tier1_select_function_call(function, node);
            const uint32_t use_first = plan->effective_use_offsets[node];
            // The register this node's own first use wants it in, which its dying tie operand may take in its turn.
            uint32_t wanted = UINT8_MAX;
            if ((s->flags[node] & BUSTER_TIER1_SWEEP_VALUE) != 0)
            {
                const bool live = seen[node] == stamp;
                s->def_next[node] = live ? s->next_use[node] : BUSTER_TIER1_SWEEP_DEAD;
                s->flags[node] |= live && calls_below > first_calls[node] ? BUSTER_TIER1_SWEEP_CROSSES : 0;
                wanted = live && s->hint_at[node] == s->def_next[node] && !calls && function->op[node] != IR_PHI ? s->hint[node] : UINT8_MAX;
                if (live && (s->flags[node] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0)
                {
                    s->def_local_crosses[node] = calls_below > first_calls[node] ? 1u : 0u;
                    if (calls_below > first_calls[node])
                    {
                        s->call_weight[node] += (float)s->frequency[block];
                        if (s->static_calls[node] < UINT16_MAX)
                        {
                            s->static_calls[node] += 1u;
                        }
                    }
                    if (next_shift < last_use[node])
                    {
                        s->avoid_fixed[node] |= 1u;
                    }
                    if (next_div < last_use[node])
                    {
                        s->avoid_fixed[node] |= 2u;
                    }
                    const uint32_t dcls = (s->flags[node] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL;
                    if (live_count[dcls] != 0u)
                    {
                        live_count[dcls] -= 1u;
                    }
                }
            }
            // A call's arguments' registers (and indirect call's callee), and a return's.
            uint8_t places[BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 2];
            const uint32_t use_count = plan->effective_use_offsets[node + 1] - use_first;
            const bool placed = calls && use_count <= BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 2;
            if (placed)
            {
                const IrCall* call = &function->calls[function->b[node]];
                const bool indirect = function->op[node] == IR_CALL_INDIRECT;
                const uint8_t callee_reg = indirect ? tier1_select_callee_register(function, call) : UINT8_MAX;
                Tier1SelectPlaces taken = { 0 };
                for (uint32_t a = 0; a < use_count; a += 1)
                {
                    const Tier1SelectPlace place = a < call->argument_count ? tier1_select_argument_place(function, call, a, &taken) : (Tier1SelectPlace){ .kind = BUSTER_TIER1_PLACE_STACK };
                    places[a] = place.kind == BUSTER_TIER1_PLACE_GENERAL && place.index < BUSTER_ABI_INTEGER_ARGUMENTS ? tier1_select_parameter_registers[place.index] :
                                place.kind == BUSTER_TIER1_PLACE_VECTOR ? (uint8_t)(32 + place.index) :
                                indirect && a == call->argument_count ? callee_reg : UINT8_MAX;
                }
            }
            const uint32_t returned = pattern->rule == TIER1_RULE_RETURN ? X86_REGISTER_RAX : pattern->rule == TIER1_RULE_FLOAT_RETURN ? 32u : UINT8_MAX;
            uint32_t tie_target = BUSTER_IR_NONE;
            if ((wanted != UINT8_MAX || s->avoid_fixed[node] != 0u) && !calls && returned == UINT8_MAX && function->op[node] != IR_PHI)
            {
                uint32_t t1 = BUSTER_IR_NONE;
                uint32_t t2 = BUSTER_IR_NONE;
                tier1_select_ties(plan, node, &t1, &t2);
                const bool ok1 = t1 < count && seen[t1] != stamp && ((s->flags[t1] ^ s->flags[node]) & BUSTER_TIER1_SWEEP_FLOAT) == 0;
                const bool ok2 = t2 < count && seen[t2] != stamp && ((s->flags[t2] ^ s->flags[node]) & BUSTER_TIER1_SWEEP_FLOAT) == 0;
                if (wanted != UINT8_MAX)
                {
                    tie_target = ok1 ? t1 : ok2 ? t2 : BUSTER_IR_NONE;
                }
                if (s->avoid_fixed[node] != 0u)
                {
                    if (ok1)
                    {
                        s->avoid_fixed[t1] |= s->avoid_fixed[node];
                    }
                    if (ok2)
                    {
                        s->avoid_fixed[t2] |= s->avoid_fixed[node];
                    }
                }
            }
            if (calls && live_count[BUSTER_TIER1_SWEEP_GENERAL] > max_call_live)
            {
                max_call_live = live_count[BUSTER_TIER1_SWEEP_GENERAL];
            }
            calls_below += calls ? 1 : 0;
            if (pattern->rule == TIER1_RULE_SHIFT)
            {
                next_shift = node;
            }
            else if (pattern->rule == TIER1_RULE_DIVIDE)
            {
                next_div = node;
            }
            for (uint32_t u = plan->effective_use_offsets[node + 1]; u > use_first; u -= 1)
            {
                const uint32_t value = plan->effective_use_values[u - 1];
                if (value < count)
                {
                    const bool live = seen[value] == stamp;
                    s->weight[value] += (float)s->frequency[block];
                    if (s->static_reads[value] < UINT16_MAX)
                    {
                        s->static_reads[value] += 1u;
                    }
                    s->use_next[u - 1] = live ? s->next_use[value] : BUSTER_TIER1_SWEEP_DEAD;
                    if (instruction_blocks[value] != block && 2u * rpo_first < s->val_min_pos[value])
                    {
                        s->val_min_pos[value] = 2u * rpo_first;
                    }
                    if (2u * rpo_node + 1u > s->val_max_pos[value])
                    {
                        s->val_max_pos[value] = 2u * rpo_node + 1u;
                    }
                    if (read_stamp[value] != stamp)
                    {
                        read_stamp[value] = stamp;
                        block_read_count[value] = 0;
                    }
                    if (block_read_count[value] < UINT16_MAX)
                    {
                        block_read_count[value] += 1u;
                    }
                    if (instruction_blocks[value] == block && s->def_local_reads[value] < UINT16_MAX)
                    {
                        s->def_local_reads[value] += 1u;
                    }
                    const uint32_t fixed_hint = pattern->rule == TIER1_RULE_SHIFT && value == pattern->values[1] ? X86_REGISTER_RCX :
                                                pattern->rule == TIER1_RULE_DIVIDE && value == pattern->values[0] ? X86_REGISTER_RAX : UINT8_MAX;
                    const uint32_t hinted = placed ? places[u - 1 - use_first] :
                                            returned != UINT8_MAX && value == pattern->values[0] ? returned :
                                            fixed_hint != UINT8_MAX ? fixed_hint :
                                            !live && value == tie_target ? wanted : UINT8_MAX;
                    if (hinted != UINT8_MAX)
                    {
                        s->hint[value] = (uint8_t)hinted;
                        s->hint_at[value] = node;
                    }
                    if (!live)
                    {
                        seen[value] = stamp;
                        first_calls[value] = calls_below;
                        last_use[value] = node;
                        if ((s->flags[value] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0)
                        {
                            const uint32_t vcls = (s->flags[value] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL;
                            live_count[vcls] += 1u;
                            if (live_count[vcls] > peak[vcls])
                            {
                                peak[vcls] = live_count[vcls];
                            }
                        }
                    }
                    if (read[value] != stamp)
                    {
                        read[value] = stamp;
                        if (instruction_blocks[value] != block && ((s->flags[value] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0 || s->resident_reg[value] != UINT8_MAX))
                        {
                            touched[touched_count++] = value;
                        }
                    }
                    s->next_use[value] = node;
                }
            }
        }
    }
    s->block_calls[block] = calls_below != 0;
    if (max_call_live != 0 && s->frequency[block] > 0.0)
    {
        const uint32_t live_g = max_call_live < 6u ? max_call_live : 6u;
        for (uint32_t c_idx = 0; c_idx < live_g; c_idx += 1)
        {
            s->callee_freq[c_idx] += s->frequency[block];
        }
    }
    s->block_peak[2 * block] = peak[0];
    s->block_peak[2 * block + 1] = peak[1];
    s->first_offsets[2 * block] = *listed;
    for (uint32_t t = 0; t < touched_count; t += 1)
    {
        const uint32_t value = touched[t];
        const uint8_t cross = calls_below > first_calls[value] ? 1u : 0u;
        s->first_values[*listed] = value;
        s->first_positions[*listed] = s->next_use[value];
        s->first_counts[*listed] = read_stamp[value] == stamp ? block_read_count[value] : 0u;
        s->first_crosses[*listed] = cross;
        *listed += 1u;
        if (cross != 0u)
        {
            s->flags[value] |= BUSTER_TIER1_SWEEP_CROSSES;
            s->call_weight[value] += (float)s->frequency[block];
            if (s->static_calls[value] < UINT16_MAX)
            {
                s->static_calls[value] += 1u;
            }
        }
        if (next_shift < last_use[value])
        {
            s->avoid_fixed[value] |= 1u;
        }
        if (next_div < last_use[value])
        {
            s->avoid_fixed[value] |= 2u;
        }
    }
    s->first_offsets[2 * block + 1] = *listed;
    block_scanned[block] = 1;
    // A value that is live through a block with a call crosses it; one live through a shift or divide avoids its fixed registers.
    const uint64_t* own = &s->live_in[(uint64_t)block * words];
    const uint8_t block_avoid = (next_shift < end ? 1u : 0u) | (next_div < end ? 2u : 0u);
    for (uint32_t w = 0; (calls_below != 0 || block_avoid != 0u) && w < words; w += 1)
    {
        for (uint64_t left = s->live[w] & own[w]; left != 0; left &= left - 1)
        {
            const uint32_t value = s->global_values[w * 64 + (uint32_t)__builtin_ctzll(left)];
            s->avoid_fixed[value] |= block_avoid;
            if (calls_below != 0)
            {
                s->flags[value] |= BUSTER_TIER1_SWEEP_CROSSES;
                if (read[value] != stamp)
                {
                    s->call_weight[value] += (float)s->frequency[block];
                    if (s->static_calls[value] < UINT16_MAX)
                    {
                        s->static_calls[value] += 1u;
                    }
                }
            }
        }
    }
}

// The backward scans: see the header. Blocks are walked in reverse RPO order so forward successors already have
// `first_values` and weighted distances computed before predecessors inspect them.
static bool tier1_sweep_liveness(Tier1Sweep* s)
{
    const IrFunction* function = s->function;
    const Tier1SelectPlan* plan = s->plan;
    const IrCfg* cfg = s->cfg;
    const uint32_t count = s->count;
    const uint32_t blocks = s->blocks;
    bool ok = tier1_sweep_global_liveness(s);
    uint32_t* seen = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
    uint32_t* first_calls = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
    uint32_t* last_use = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
    uint32_t* read = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
    uint32_t* touched = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
    uint8_t* block_scanned = ir_allocate(s->scratch, (uint64_t)blocks + 1, 1, &ok);
    uint16_t* block_read_count = ir_allocate(s->scratch, (uint64_t)count + 1, 2, &ok);
    uint32_t* read_stamp = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
    for (uint32_t v = 0; ok && v < count; v += 1)
    {
        const uint32_t b_def = cfg->instruction_blocks[v];
        const uint32_t p = function->op[v] == IR_PARAM ? 0u : function->op[v] == IR_PHI ? 2u * s->rpo_block_start[b_def] : 2u * tier1_sweep_rpo_node(s, b_def, v) + 1u;
        s->val_min_pos[v] = p;
        s->val_max_pos[v] = p + 1u;
    }
    for (uint32_t b = 0; ok && b < blocks; b += 1)
    {
        for (uint32_t phi = function->block_offsets[b]; phi < function->block_offsets[b + 1] && function->op[phi] == IR_PHI; phi += 1)
        {
            if (plan->covered[phi] == 0 && (s->flags[phi] & BUSTER_TIER1_SWEEP_VALUE) != 0)
            {
                for (uint32_t e = cfg->predecessor_offsets[b]; e < cfg->predecessor_offsets[b + 1]; e += 1)
                {
                    const uint32_t pred = cfg->predecessors[e];
                    const uint32_t pred_len = function->block_offsets[pred + 1] - function->block_offsets[pred];
                    const uint32_t p_exit = 2u * (s->rpo_block_start[pred] + pred_len);
                    const uint32_t p_min = p_exit > 0u ? p_exit - 1u : 0u;
                    s->val_min_pos[phi] = p_min < s->val_min_pos[phi] ? p_min : s->val_min_pos[phi];
                    s->val_max_pos[phi] = p_exit > s->val_max_pos[phi] ? p_exit : s->val_max_pos[phi];
                }
            }
        }
    }
    uint32_t listed = 0;
    for (uint32_t k = blocks; ok && k > s->ordered; k -= 1)
    {
        tier1_sweep_liveness_block(s, s->order[k - 1], &listed, seen, first_calls, last_use, read, touched, block_scanned, block_read_count, read_stamp);
    }
    for (uint32_t block = 0; ok && block < blocks; block += 1)
    {
        if (s->visited[block] == 0)
        {
            tier1_sweep_liveness_block(s, block, &listed, seen, first_calls, last_use, read, touched, block_scanned, block_read_count, read_stamp);
        }
    }
    if (ok)
    {
        uint32_t budget = 0;
        for (uint32_t c_idx = 0; c_idx < 6u; c_idx += 1)
        {
            budget += s->callee_freq[c_idx] > 2.0 ? 1u : 0u;
        }
        s->callee_budget = budget;
    }
    return ok;
}

static void tier1_sweep_webs(Tier1Sweep* s)
{
    const IrFunction* function = s->function;
    const Tier1SelectPlan* plan = s->plan;
    const uint32_t count = s->count;
    const uint32_t blocks = s->blocks;
    const uint64_t mark = s->scratch->length;
    bool ok = true;
    uint32_t* phi_block_stamp = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
    uint8_t* web_has_phi = ir_allocate(s->scratch, (uint64_t)count + 1, 1, &ok);
    float* web_hint_weight = ir_allocate(s->scratch, (uint64_t)count + 1, sizeof(float), &ok);
    for (uint32_t v = 0; v < count; v += 1)
    {
        s->phi_web[v] = ok ? v : BUSTER_TIER1_SWEEP_NONE;
    }
    if (ok)
    {
        for (uint32_t b = 0; b < blocks; b += 1)
        {
            for (uint32_t phi = function->block_offsets[b]; phi < function->block_offsets[b + 1] && function->op[phi] == IR_PHI; phi += 1)
            {
                if (plan->covered[phi] == 0 && (s->flags[phi] & BUSTER_TIER1_SWEEP_VALUE) != 0 && (s->flags[phi] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0)
                {
                    const uint32_t first = function->a[phi];
                    const uint32_t incoming = function->b[phi];
                    for (uint32_t k = 0; k < incoming; k += 1)
                    {
                        const uint32_t val = function->extra[first + 2 * k + 1];
                        if (val < count && plan->covered[val] == 0 && val != phi &&
                            (s->flags[val] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0 &&
                            ((s->flags[val] ^ s->flags[phi]) & BUSTER_TIER1_SWEEP_FLOAT) == 0 &&
                            !tier1_sweep_live_in(s, b, val) && phi_block_stamp[val] != b + 1u)
                        {
                            phi_block_stamp[val] = b + 1u;
                            uint32_t a = phi;
                            while (s->phi_web[a] != a)
                            {
                                s->phi_web[a] = s->phi_web[s->phi_web[a]];
                                a = s->phi_web[a];
                            }
                            uint32_t bv = val;
                            while (s->phi_web[bv] != bv)
                            {
                                s->phi_web[bv] = s->phi_web[s->phi_web[bv]];
                                bv = s->phi_web[bv];
                            }
                            if (a != bv)
                            {
                                s->phi_web[bv] = a;
                            }
                        }
                    }
                }
            }
        }
        for (uint32_t v = 0; v < count; v += 1)
        {
            uint32_t r = v;
            while (s->phi_web[r] != r)
            {
                s->phi_web[r] = s->phi_web[s->phi_web[r]];
                r = s->phi_web[r];
            }
            s->phi_web[v] = r;
            if (function->op[v] == IR_PHI && (s->flags[v] & BUSTER_TIER1_SWEEP_VALUE) != 0 && (s->flags[v] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0)
            {
                web_has_phi[r] = 1u;
            }
        }
        for (uint32_t v = 0; v < count; v += 1)
        {
            const uint32_t r = s->phi_web[v];
            if (web_has_phi[r] == 0u)
            {
                s->phi_web[v] = BUSTER_TIER1_SWEEP_NONE;
            }
            else
            {
                if (s->hint[v] != UINT8_MAX && s->hint_at[v] == s->def_next[v] && s->def_next[v] != BUSTER_TIER1_SWEEP_DEAD &&
                    (s->web_hint[r] == UINT8_MAX || s->weight[v] > web_hint_weight[r]))
                {
                    s->web_hint[r] = s->hint[v];
                    web_hint_weight[r] = s->weight[v];
                }
                const uint32_t vb = s->cfg->instruction_blocks[v];
                if (function->op[v] == IR_PHI && s->loop_end[vb] != 0 && (s->flags[v] & BUSTER_TIER1_SWEEP_CROSSES) != 0 &&
                    (s->weight[v] > BUSTER_TIER1_SWEEP_SAVE_WEIGHT || (s->static_calls[v] >= 2u && s->static_reads[v] >= 3u)))
                {
                    s->web_flags[r] |= 1u;
                }
            }
        }
    }
    arena_pop_to(s->scratch, mark);
}

static void tier1_sweep_memory(Tier1Sweep* s, uint32_t class, uint32_t location, bool load, uint32_t kind, uint32_t index);

static bool tier1_sweep_can_share_slot(const Tier1Sweep* s, uint32_t block, uint32_t value, uint32_t slot)
{
    bool ok = slot < s->slot_count && s->slot_members[slot] < 16u &&
              (s->function->type[value] == IR_V4I32) == (s->slot_wide[slot] != 0);
    for (uint32_t m = ok ? s->slot_value[slot] : BUSTER_TIER1_SWEEP_NONE; ok && m != BUSTER_TIER1_SWEEP_NONE; m = s->slot_next[m])
    {
        const uint32_t m_block = s->cfg->instruction_blocks[m];
        ok = m != value && m_block != block &&
             !tier1_sweep_live_in(s, block, m) &&
             !tier1_sweep_live_in(s, m_block, value) &&
             ((s->flags[value] ^ s->flags[m]) & BUSTER_TIER1_SWEEP_FLOAT) == 0;
    }
    return ok;
}

static void tier1_sweep_join_slot(Tier1Sweep* s, uint32_t value, uint32_t shared_slot, uint8_t extra_flags)
{
    const uint32_t root = s->slot_value[shared_slot];
    const uint32_t pid = s->global_ids[value];
    s->home[value] = shared_slot;
    s->flags[value] |= BUSTER_TIER1_SWEEP_SPILLED | extra_flags;
    if ((extra_flags & (BUSTER_TIER1_SWEEP_PHI_MEMORY | BUSTER_TIER1_SWEEP_AT_DEFINITION)) != 0 && pid != BUSTER_TIER1_SWEEP_NONE)
    {
        s->always[pid / 64] |= UINT64_C(1) << (pid % 64);
    }
    s->slot_next[value] = s->slot_next[root];
    s->slot_next[root] = value;
    s->slot_members[shared_slot] += 1u;
    if (s->val_min_pos[value] < s->val_min_pos[root])
    {
        s->val_min_pos[root] = s->val_min_pos[value];
    }
    if (s->val_max_pos[value] > s->val_max_pos[root])
    {
        s->val_max_pos[root] = s->val_max_pos[value];
    }
}

// A slot for the value, where it has none, sharing a phi-web slot when interference allows.
static void tier1_sweep_home(Tier1Sweep* s, uint32_t value)
{
    if ((s->flags[value] & (BUSTER_TIER1_SWEEP_RECOMPUTED | BUSTER_TIER1_SWEEP_SPILLED)) == 0)
    {
        uint32_t shared_slot = BUSTER_TIER1_SWEEP_NONE;
        if (s->has_phis && (s->off & BUSTER_TIER1_SWEEP_OFF_PHI_HINTS) == 0)
        {
            const uint32_t def_block = s->cfg->instruction_blocks[value];
            const uint32_t pof = s->phi_of[value];
            if (pof < s->count && (s->flags[pof] & BUSTER_TIER1_SWEEP_SPILLED) != 0 &&
                tier1_sweep_can_share_slot(s, def_block, value, s->home[pof]))
            {
                shared_slot = s->home[pof];
            }
            else
            {
                const uint32_t web = s->phi_web[value];
                if (web != BUSTER_TIER1_SWEEP_NONE && s->web_slot[web] != BUSTER_TIER1_SWEEP_NONE &&
                    tier1_sweep_can_share_slot(s, def_block, value, s->web_slot[web]))
                {
                    shared_slot = s->web_slot[web];
                }
            }
        }
        if (shared_slot != BUSTER_TIER1_SWEEP_NONE)
        {
            tier1_sweep_join_slot(s, value, shared_slot, 0u);
        }
        else
        {
            s->flags[value] |= BUSTER_TIER1_SWEEP_SPILLED;
            s->home[value] = s->slot_count;
            s->slot_wide[s->slot_count] = s->function->type[value] == IR_V4I32;
            s->slot_value[s->slot_count] = value;
            s->slot_next[value] = BUSTER_TIER1_SWEEP_NONE;
            s->slot_members[s->slot_count] = 1u;
            s->slot_min_pos[s->slot_count] = UINT32_MAX;
            s->slot_max_pos[s->slot_count] = 0u;
            s->slot_hotness[s->slot_count] = 0.0f;
            s->slot_referenced[s->slot_count] = 0u;
            s->slot_count += 1;
            if (s->has_phis && s->phi_web[value] != BUSTER_TIER1_SWEEP_NONE && s->web_slot[s->phi_web[value]] == BUSTER_TIER1_SWEEP_NONE)
            {
                s->web_slot[s->phi_web[value]] = s->home[value];
            }
        }
    }
}

// The value's slot holds it wherever it is live: stored once after its definition by the finish, or a phi the edges
// store.
static void tier1_sweep_always(Tier1Sweep* s, uint32_t value, uint8_t flag)
{
    const uint32_t id = s->global_ids[value];
    tier1_sweep_home(s, value);
    s->flags[value] |= flag;
    if (id != BUSTER_TIER1_SWEEP_NONE)
    {
        s->always[id / 64] |= UINT64_C(1) << (id % 64);
    }
}

static void tier1_sweep_phi_memory(Tier1Sweep* s, uint32_t block, uint32_t phi, uint32_t preferred_target)
{
    const IrFunction* function = s->function;
    uint32_t shared_slot = BUSTER_TIER1_SWEEP_NONE;
    if (preferred_target < s->count && (s->flags[preferred_target] & BUSTER_TIER1_SWEEP_SPILLED) != 0 &&
        tier1_sweep_can_share_slot(s, block, phi, s->home[preferred_target]))
    {
        shared_slot = s->home[preferred_target];
    }
    if (shared_slot == BUSTER_TIER1_SWEEP_NONE && s->has_phis)
    {
        const uint32_t pof = s->phi_of[phi];
        if (pof < s->count && (s->flags[pof] & BUSTER_TIER1_SWEEP_SPILLED) != 0 &&
            tier1_sweep_can_share_slot(s, block, phi, s->home[pof]))
        {
            shared_slot = s->home[pof];
        }
        else if (s->phi_web[phi] != BUSTER_TIER1_SWEEP_NONE && s->web_slot[s->phi_web[phi]] != BUSTER_TIER1_SWEEP_NONE &&
                 tier1_sweep_can_share_slot(s, block, phi, s->web_slot[s->phi_web[phi]]))
        {
            shared_slot = s->web_slot[s->phi_web[phi]];
        }
    }
    const uint32_t first = function->a[phi];
    const uint32_t incoming = function->b[phi];
    for (uint32_t k = 0; shared_slot == BUSTER_TIER1_SWEEP_NONE && k < incoming; k += 1)
    {
        const uint32_t cand = function->extra[first + 2 * k + 1];
        if (cand < s->count && (s->flags[cand] & BUSTER_TIER1_SWEEP_SPILLED) != 0 &&
            tier1_sweep_can_share_slot(s, block, phi, s->home[cand]))
        {
            shared_slot = s->home[cand];
        }
    }
    if (shared_slot != BUSTER_TIER1_SWEEP_NONE)
    {
        tier1_sweep_join_slot(s, phi, shared_slot, BUSTER_TIER1_SWEEP_PHI_MEMORY);
    }
    else
    {
        tier1_sweep_always(s, phi, BUSTER_TIER1_SWEEP_PHI_MEMORY);
    }
    if (s->has_phis && s->phi_web[phi] != BUSTER_TIER1_SWEEP_NONE && s->web_slot[s->phi_web[phi]] == BUSTER_TIER1_SWEEP_NONE)
    {
        s->web_slot[s->phi_web[phi]] = s->home[phi];
    }
}

// Whether the value is recoverable without its register on the path being swept: a recomputed one is, and one whose
// slot holds it.
static bool tier1_sweep_saved(const Tier1Sweep* s, uint32_t value)
{
    const uint32_t id = s->global_ids[value];
    const uint8_t flags = s->flags[value];
    const bool here = id != BUSTER_TIER1_SWEEP_NONE ? (s->stored[id / 64] >> (id % 64) & 1) != 0 : (flags & BUSTER_TIER1_SWEEP_STORED) != 0;
    return here || (flags & (BUSTER_TIER1_SWEEP_RECOMPUTED | BUSTER_TIER1_SWEEP_AT_DEFINITION | BUSTER_TIER1_SWEEP_PHI_MEMORY)) != 0;
}

// The value, which is in a register, must be recoverable without it from here on. A recomputed one is, and one this
// path has stored. Any other is stored here, where it is first put out, unless this block lies deeper in loops or runs
// more often than its definition, in which case it is stored once right after its definition instead.
static void tier1_sweep_save(Tier1Sweep* s, uint32_t value)
{
    if (!tier1_sweep_saved(s, value))
    {
        const uint32_t location = s->registers[value];
        const uint32_t id = s->global_ids[value];
        const uint32_t def_block = s->cfg->instruction_blocks[value];
        const double f_cur = s->frequency[s->block];
        const double f_def = s->frequency[def_block];
        bool promote = (s->off & BUSTER_TIER1_SWEEP_OFF_LAZY_STORES) != 0;
        if (id != BUSTER_TIER1_SWEEP_NONE)
        {
            const uint32_t d_cur = s->loop_depth[s->block];
            const uint32_t d_def = s->loop_depth[def_block];
            const uint32_t def_end = s->function->block_offsets[def_block + 1];
            const bool is_dispatch = def_end > s->function->block_offsets[def_block] &&
                                     s->function->op[def_end - 1] == IR_BR_INDIRECT &&
                                     s->cfg->successor_offsets[def_block + 1] - s->cfg->successor_offsets[def_block] > 1u;
            const uint32_t existing_cnt = s->val_lazy_count[value];
            const double existing_freq = (double)s->val_lazy_freq[value];
            const bool multi_spill = existing_cnt != 0u && ((d_cur > d_def && existing_cnt >= 2u) || existing_freq + f_cur >= 0.75 * f_def);
            promote = promote || (is_dispatch ? f_cur > f_def : (f_cur >= f_def || multi_spill));
        }
        if (promote || location == UINT8_MAX)
        {
            tier1_sweep_always(s, value, BUSTER_TIER1_SWEEP_AT_DEFINITION);
        }
        else
        {
            tier1_sweep_home(s, value);
            if (s->val_lazy_count[value] < UINT8_MAX)
            {
                s->val_lazy_count[value] += 1u;
            }
            s->val_lazy_freq[value] += (float)f_cur;
            tier1_sweep_memory(s, location >= 32 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL, location, false, BUSTER_TIER1_SWEEP_PATCH_SLOT, s->home[value]);
            s->emitted->spill_stores += 1;
            if (id != BUSTER_TIER1_SWEEP_NONE)
            {
                s->stored[id / 64] |= UINT64_C(1) << (id % 64);
            }
            else
            {
                s->flags[value] |= BUSTER_TIER1_SWEEP_STORED;
            }
        }
    }
}

static void tier1_sweep_release(Tier1Sweep* s, uint32_t location)
{
    const uint32_t value = s->owner[location];
    if (value != BUSTER_TIER1_SWEEP_NONE)
    {
        s->registers[value] = UINT8_MAX;
        s->owner[location] = BUSTER_TIER1_SWEEP_NONE;
        s->held &= ~(UINT64_C(1) << location);
    }
}

static void tier1_sweep_evict(Tier1Sweep* s, uint32_t location)
{
    const uint32_t value = s->owner[location];
    if (value != BUSTER_TIER1_SWEEP_NONE)
    {
        tier1_sweep_save(s, value);
        tier1_sweep_release(s, location);
    }
}

static void tier1_sweep_hold(Tier1Sweep* s, uint32_t location, uint32_t value)
{
    s->owner[location] = value;
    s->held |= UINT64_C(1) << location;
    s->registers[value] = (uint8_t)location;
    s->used_callee |= location < 16 ? (uint32_t)(s->callee >> location & 1) << location : 0;
}

static bool tier1_sweep_worth_callee(const Tier1Sweep* s, uint32_t value)
{
    return (s->call_weight[value] >= 0.75f && s->weight[value] > BUSTER_TIER1_SWEEP_SAVE_WEIGHT) ||
           (s->call_weight[value] >= 1.0f && s->weight[value] >= 1.0f) ||
           (s->static_calls[value] >= 2u && s->static_reads[value] >= 3u) ||
           (s->static_calls[value] >= 1u && s->static_reads[value] >= 4u && s->call_weight[value] >= 0.125f);
}

// Whether a value asks for a callee-saved register: one that lives across a call, where the frame already saves a
// free one outside `pinned`, or where its uses weigh more than a register's save and restore.
static bool tier1_sweep_keeps(const Tier1Sweep* s, uint32_t value, uint64_t pinned)
{
    const bool crosses = (s->flags[value] & (BUSTER_TIER1_SWEEP_CROSSES | BUSTER_TIER1_SWEEP_RECOMPUTED)) == BUSTER_TIER1_SWEEP_CROSSES;
    const bool paid = (s->callee & s->used_callee & ~s->held & ~pinned) != 0;
    return crosses && (paid || tier1_sweep_worth_callee(s, value) || (s->off & BUSTER_TIER1_SWEEP_OFF_WEIGHTS) != 0);
}

// A register of `class` outside `pinned` for a value: `wanted` where it is free, else a free one of the kind it asks for
// (callee-saved where its range crosses a call) outside `soft_avoid`, else any preferred free one, else any free one,
// else the one whose holder's next use is farthest, a holder that costs no store first among equals, and lowest dynamic
// weight on exact distance ties. BUSTER_TIER1_SWEEP_NONE where every one is pinned.
static uint32_t tier1_sweep_choose_avoid(Tier1Sweep* s, uint32_t class, uint64_t pinned, bool crosses, uint32_t wanted, uint64_t soft_avoid)
{
    const uint64_t candidates = s->allocatable & tier1_sweep_class_mask(class) & ~pinned;
    const uint64_t free = candidates & ~s->held;
    uint32_t victim = BUSTER_TIER1_SWEEP_NONE;
    uint64_t victim_key = 0;
    float victim_weight = 0.0f;
    for (uint64_t left = free == 0 ? candidates : 0; left != 0; left &= left - 1)
    {
        const uint32_t location = (uint32_t)__builtin_ctzll(left);
        const uint32_t value = s->owner[location];
        const uint64_t key = (uint64_t)s->next_use[value] << 1 | (tier1_sweep_saved(s, value) ? 1u : 0u);
        const float weight = s->weight[value];
        if (victim == BUSTER_TIER1_SWEEP_NONE || key > victim_key || (key == victim_key && weight < victim_weight))
        {
            victim = location;
            victim_key = key;
            victim_weight = weight;
        }
    }
    const uint64_t preferred = crosses ? free & s->callee : free & ~s->callee;
    const uint64_t quiet = preferred & ~soft_avoid;
    const uint64_t quiet_free = free & ~soft_avoid;
    const bool granted = wanted < BUSTER_TIER1_SWEEP_LOCATIONS && (free >> wanted & 1) != 0;
    uint32_t chosen = granted ? wanted : quiet != 0 ? (uint32_t)__builtin_ctzll(quiet) : preferred != 0 ? (uint32_t)__builtin_ctzll(preferred) : quiet_free != 0 ? (uint32_t)__builtin_ctzll(quiet_free) : free != 0 ? (uint32_t)__builtin_ctzll(free) : victim;
    if (free == 0 && victim != BUSTER_TIER1_SWEEP_NONE)
    {
        tier1_sweep_evict(s, victim);
    }
    if (chosen == BUSTER_TIER1_SWEEP_NONE)
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_ALLOCATION, BUSTER_IR_NONE);
        chosen = class == BUSTER_TIER1_SWEEP_VECTOR ? 32 : X86_REGISTER_RAX;
    }
    return chosen;
}

// A load or a store of a register at a frame place (a value's slot, or a class's temporary), patched in the finish.
static void tier1_sweep_memory(Tier1Sweep* s, uint32_t class, uint32_t location, bool load, uint32_t kind, uint32_t index)
{
    // A floating value's eight bytes; a 16-byte vector's slot whole, and the vector class's temporary where the
    // function has such a vector.
    const bool wide = kind == BUSTER_TIER1_SWEEP_PATCH_SLOT ? s->slot_wide[index] != 0 : s->wide;
    const Tier1SelectFloatForms* forms = tier1_select_class_forms(wide ? 16 : 8, s->encoding);
    const X86Instruction record = {
        .reg = (uint8_t)(location & 15),
        .rm = X86_REGISTER_RSP,
        .mode = BUSTER_X86_MEMORY_BASE,
        .form = class == BUSTER_TIER1_SWEEP_VECTOR ? (load ? forms->load : forms->store) : (load ? X86_FORM_MOV_R64_RM64 : X86_FORM_MOV_RM64_R64),
    };
    tier1_sweep_append(s, record);
    tier1_sweep_patch(s, s->buffer.count - 1, kind, index);
}

// Node `node`'s records by its rule, from the registers as they stand: its expansion, with a folded frame object's
// place left to the finish and a symbol's reference made (tier1_emit_cfg_kernel's, without a planned frame).
static Tier1SelectRecords tier1_sweep_expand(Tier1Sweep* s, uint32_t node, LinkReference* reference, bool* referenced, uint32_t* object)
{
    const Tier1SelectPattern* pattern = &s->plan->patterns[node];
    Tier1SelectHoles holes = tier1_select_holes(s->plan, s->registers, node);
    holes.vex = s->holes.vex;
    holes.sse = s->holes.sse;
    holes.avx2 = s->holes.avx2;
    holes.unsigned_dword_memory_forms = s->holes.unsigned_dword_memory_forms;
    holes.unsigned_i64_float_forms = s->holes.unsigned_i64_float_forms;
    holes.opmask = s->holes.opmask;
    const bool symbol = pattern->rip && pattern->stack_object != BUSTER_IR_NONE;
    const bool placed = pattern->stack_object != BUSTER_IR_NONE && !symbol;
    *referenced = false;
    *object = BUSTER_IR_NONE;
    if (placed)
    {
        holes.memory.rm = X86_REGISTER_RSP;
        holes.memory.displacement = pattern->displacement;
        *object = pattern->stack_object;
    }
    Tier1SelectRecords records = tier1_select_expand(&holes);
    if (records.overflowed)
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, node);
    }
    if (symbol)
    {
        uint32_t at = UINT32_MAX;
        uint32_t found = 0;
        for (uint32_t r = 0; r < records.count; r += 1)
        {
            const bool rip = (records.records[r].mode & (BUSTER_X86_MODE_MEMORY | BUSTER_X86_MODE_RIP)) == (BUSTER_X86_MODE_MEMORY | BUSTER_X86_MODE_RIP);
            at = rip ? r : at;
            found += rip;
        }
        const uint32_t target = pattern->stack_object;
        const uint8_t access = s->options->symbol_access != NULL && target < s->options->symbol_count ? s->options->symbol_access[target] : BUSTER_TIER1_ACCESS_DIRECT;
        if (found == 1 && access == BUSTER_TIER1_ACCESS_DIRECT)
        {
            records.records[at].form |= BUSTER_X86_FORM_FIXUP;
            records.records[at].displacement = 0;
            *reference = (LinkReference){ .instruction = at, .field = X86_FIXUP_DISPLACEMENT, .kind = BUSTER_LINK_FIXUP_PC32, .target = target, .addend = pattern->displacement };
            *referenced = true;
        }
        else
        {
            BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, node);
        }
    }
    if (pattern->rule == TIER1_RULE_STACK_ADDRESS)
    {
        if (records.count == 1)
        {
            records.records[0].rm = X86_REGISTER_RSP;
            records.records[0].displacement = 0;
            *object = (uint32_t)pattern->immediate;
        }
        else
        {
            BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_FRAME, node);
        }
    }
    if (pattern->rule == TIER1_RULE_SYMBOL_ADDRESS)
    {
        const uint32_t target = (uint32_t)pattern->immediate;
        const uint8_t access = s->options->symbol_access != NULL && target < s->options->symbol_count ? s->options->symbol_access[target] : BUSTER_TIER1_ACCESS_DIRECT;
        const bool got = access == BUSTER_TIER1_ACCESS_GOT;
        if (records.count == 1 && !records.requested && (got || access == BUSTER_TIER1_ACCESS_DIRECT))
        {
            const X86Instruction slot = { .form = X86_FORM_MOV_R64_RM64 | BUSTER_X86_FORM_FIXUP, .reg = records.records[0].reg, .mode = BUSTER_X86_MEMORY_RIP };
            records.records[0] = got ? slot : records.records[0];
            *reference = (LinkReference){ .instruction = 0, .field = X86_FIXUP_DISPLACEMENT, .kind = got ? BUSTER_LINK_FIXUP_LOAD_GOT : BUSTER_LINK_FIXUP_PC32, .target = target, .addend = 0 };
            *referenced = true;
        }
        else
        {
            BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, node);
        }
    }
    return records;
}

static uint8_t tier1_sweep_reverse_condition(uint32_t condition)
{
    return (uint8_t)(condition == IR_LT ? IR_GT : condition == IR_LE ? IR_GE : condition == IR_GT ? IR_LT : condition == IR_GE ? IR_LE :
                     condition == IR_ULT ? IR_UGT : condition == IR_ULE ? IR_UGE : condition == IR_UGT ? IR_ULT : condition == IR_UGE ? IR_ULE : condition);
}

static bool tier1_sweep_compare_immediate_fits(uint32_t operation, uint32_t width, uint64_t immediate)
{
    bool fits = false;
    if (operation == X86_OPERATION_TEST)
    {
        fits = width == 1 ? immediate <= UINT8_MAX : width == 2 ? immediate <= UINT16_MAX :
               width == 4 ? (immediate <= UINT32_MAX || (uint64_t)(int64_t)(int32_t)immediate == immediate) :
               (uint64_t)(int64_t)(int32_t)immediate == immediate;
    }
    else
    {
        fits = width == 1 ? (immediate <= UINT8_MAX || (uint64_t)(int64_t)(int8_t)immediate == immediate) :
               width == 2 ? (immediate <= UINT16_MAX || (uint64_t)(int64_t)(int16_t)immediate == immediate) :
               width == 4 ? (immediate <= UINT32_MAX || (uint64_t)(int64_t)(int32_t)immediate == immediate) :
               (uint64_t)(int64_t)(int32_t)immediate == immediate;
    }
    return fits;
}

static bool tier1_sweep_operand_foldable(const Tier1Sweep* s, uint32_t node, uint32_t value)
{
    bool foldable = false;
    if (value < s->count && s->registers[value] == UINT8_MAX &&
        (s->flags[value] & (BUSTER_TIER1_SWEEP_SPILLED | BUSTER_TIER1_SWEEP_RECOMPUTED)) == BUSTER_TIER1_SWEEP_SPILLED)
    {
        const Tier1SelectPlan* plan = s->plan;
        const uint32_t first = plan->effective_use_offsets[node];
        const uint32_t end = plan->effective_use_offsets[node + 1];
        uint32_t hits = 0;
        uint32_t matched_u = 0;
        for (uint32_t u = first; u < end; u += 1)
        {
            if (plan->effective_use_values[u] == value)
            {
                hits += 1u;
                matched_u = u;
            }
        }
        if (hits == 1u)
        {
            const uint32_t cls = (s->flags[value] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL;
            const bool has_free = (s->allocatable & tier1_sweep_class_mask(cls) & ~s->held) != 0;
            foldable = s->use_next[matched_u] >= BUSTER_TIER1_SWEEP_OUT_BASE || !has_free;
        }
    }
    return foldable;
}

static bool tier1_sweep_int_foldable(const Tier1Sweep* s, uint32_t node, uint32_t value)
{
    return value < s->count && ((s->flags[node] | s->flags[value]) & BUSTER_TIER1_SWEEP_FLOAT) == 0 && tier1_sweep_operand_foldable(s, node, value);
}

static bool tier1_sweep_fold_operand(const Tier1Sweep* s, uint32_t node, uint32_t* folded_value, uint32_t* folded_slot)
{
    uint32_t out_val = BUSTER_IR_NONE;
    uint32_t out_slot = BUSTER_IR_NONE;
    const Tier1SelectPlan* plan = s->plan;
    const Tier1SelectPattern* pattern = &plan->patterns[node];
    if (s->slot_count != 0 && (s->off & BUSTER_TIER1_SWEEP_OFF_SPILL_FOLD) == 0 && plan->covered[node] == 0 &&
        pattern->stack_object == BUSTER_IR_NONE && !pattern->rip && !pattern->compare_memory)
    {
        const uint8_t rule = pattern->rule;
        if (rule == TIER1_RULE_REGISTER)
        {
            if (pattern->width <= 8 && tier1_select_binary_form((X86Operation)pattern->operation, pattern->width) != X86_FORM_NONE)
            {
                if (tier1_sweep_int_foldable(s, node, pattern->values[1]))
                {
                    out_val = pattern->values[1];
                    out_slot = 1u;
                }
                else if (tier1_select_commutative((X86Operation)pattern->operation) && tier1_sweep_int_foldable(s, node, pattern->values[0]))
                {
                    out_val = pattern->values[0];
                    out_slot = 0u;
                }
            }
        }
        else if (rule == TIER1_RULE_IMMEDIATE)
        {
            if (pattern->operation == X86_OPERATION_IMUL && (pattern->width == 4 || pattern->width == 8) && tier1_sweep_int_foldable(s, node, pattern->values[0]))
            {
                out_val = pattern->values[0];
                out_slot = 0u;
            }
        }
        else if (rule == TIER1_RULE_COPY || rule == TIER1_RULE_TRUNCATE || rule == TIER1_RULE_ZERO_EXTEND || rule == TIER1_RULE_SIGN_EXTEND)
        {
            if (tier1_sweep_int_foldable(s, node, pattern->values[0]))
            {
                out_val = pattern->values[0];
                out_slot = 0u;
            }
        }
        else if (rule == TIER1_RULE_COMPARE || rule == TIER1_RULE_COMPARE_IMMEDIATE || rule == TIER1_RULE_BRANCH_COMPARE || rule == TIER1_RULE_SELECT_COMPARE)
        {
            const uint32_t cmp_width = rule == TIER1_RULE_SELECT_COMPARE ? pattern->source_width : pattern->width;
            if (pattern->compare_immediate)
            {
                if (tier1_sweep_compare_immediate_fits(pattern->operation, cmp_width, pattern->immediate) && tier1_sweep_int_foldable(s, node, pattern->values[0]))
                {
                    out_val = pattern->values[0];
                    out_slot = 0u;
                }
            }
            else if ((cmp_width == 4 || cmp_width == 8) && pattern->operation != X86_OPERATION_TEST)
            {
                if (tier1_sweep_int_foldable(s, node, pattern->values[1]))
                {
                    out_val = pattern->values[1];
                    out_slot = 1u;
                }
                else if (tier1_sweep_int_foldable(s, node, pattern->values[0]))
                {
                    out_val = pattern->values[0];
                    out_slot = 0u;
                }
            }
        }
        else if (rule == TIER1_RULE_BRANCH)
        {
            if (tier1_sweep_int_foldable(s, node, pattern->values[0]))
            {
                out_val = pattern->values[0];
                out_slot = 0u;
            }
        }
        else if (rule == TIER1_RULE_FLOAT_BINARY)
        {
            const uint32_t fop = (uint32_t)pattern->operation & 3u;
            if (tier1_sweep_operand_foldable(s, node, pattern->values[1]))
            {
                out_val = pattern->values[1];
                out_slot = 1u;
            }
            else if ((fop == IR_FADD - IR_FADD || fop == IR_FMUL - IR_FADD) && tier1_sweep_operand_foldable(s, node, pattern->values[0]))
            {
                out_val = pattern->values[0];
                out_slot = 0u;
            }
        }
        else if (rule == TIER1_RULE_FLOAT_COMPARE)
        {
            const uint8_t c = pattern->condition;
            if ((c == IR_EQ || c == IR_NE || c == IR_GT || c == IR_GE) && tier1_sweep_operand_foldable(s, node, pattern->values[1]))
            {
                out_val = pattern->values[1];
                out_slot = 1u;
            }
        }
        else if (rule == TIER1_RULE_FLOAT_BRANCH_COMPARE || rule == TIER1_RULE_FLOAT_SELECT_COMPARE)
        {
            if (tier1_sweep_operand_foldable(s, node, pattern->values[1]))
            {
                out_val = pattern->values[1];
                out_slot = 1u;
            }
        }
        else if (rule == TIER1_RULE_FLOAT_CONVERT)
        {
            const bool signed_ok = pattern->scale == BUSTER_TIER1_FLOAT_FROM_SIGNED && (pattern->source_width == 4 || pattern->source_width == 8);
            const bool resize_ok = pattern->scale == BUSTER_TIER1_FLOAT_RESIZE && (pattern->source_width == 4 || pattern->source_width == 8);
            const bool unsigned_ok = pattern->scale == BUSTER_TIER1_FLOAT_FROM_UNSIGNED &&
                                     (pattern->source_width == 4 || (pattern->source_width == 8 && (s->holes.unsigned_i64_float_forms & (pattern->width == 4 ? 1u : 2u)) != 0));
            if ((signed_ok || resize_ok || unsigned_ok) && tier1_sweep_operand_foldable(s, node, pattern->values[0]))
            {
                out_val = pattern->values[0];
                out_slot = 0u;
            }
        }
        else if (rule == TIER1_RULE_FLOAT_FMA)
        {
            if (tier1_sweep_operand_foldable(s, node, pattern->values[1]))
            {
                out_val = pattern->values[1];
                out_slot = 1u;
            }
        }
    }
    *folded_value = out_val;
    *folded_slot = out_slot;
    return out_val != BUSTER_IR_NONE;
}

static Tier1SelectRecords tier1_sweep_expand_folded(Tier1Sweep* s, uint32_t node, uint32_t folded_value, uint32_t folded_slot, uint32_t* patch_kind, uint32_t* patch_index)
{
    const Tier1SelectPattern* pattern = &s->plan->patterns[node];
    const uint8_t rule = pattern->rule;
    const uint8_t dst = s->function->type[node] == IR_VOID ? 0u : s->registers[node];
    const uint32_t width = pattern->width;
    Tier1SelectRecords records = { 0 };
    *patch_kind = BUSTER_TIER1_SWEEP_PATCH_SLOT;
    *patch_index = s->home[folded_value];
    if (rule == TIER1_RULE_BRANCH)
    {
        for (uint32_t r = 0; r < pattern->nops; r += 1)
        {
            tier1_select_append(&records, (X86Instruction){ .form = X86_FORM_NOP });
        }
        tier1_select_append(&records, (X86Instruction){ .form = X86_FORM_CMP_RM32_IMM8, .rm = X86_REGISTER_RSP, .mode = BUSTER_X86_MEMORY_BASE, .immediate = 0 });
        tier1_select_append(&records, (X86Instruction){ .form = X86_FORM_JNE_REL8 });
        tier1_select_append(&records, (X86Instruction){ .form = X86_FORM_JMP_REL8 });
    }
    else if (rule == TIER1_RULE_IMMEDIATE && pattern->operation == X86_OPERATION_IMUL)
    {
        for (uint32_t r = 0; r < pattern->nops; r += 1)
        {
            tier1_select_append(&records, (X86Instruction){ .form = X86_FORM_NOP });
        }
        const uint64_t imm = pattern->immediate;
        const bool small = (uint64_t)(int64_t)(int8_t)imm == imm || (width == 4 && (uint32_t)(int32_t)(int8_t)imm == (uint32_t)imm);
        const uint16_t form = width == 8 ? (small ? X86_FORM_IMUL_R64_RM64_IMM8 : X86_FORM_IMUL_R64_RM64_IMM32) :
                                           (small ? X86_FORM_IMUL_R32_RM32_IMM8 : X86_FORM_IMUL_R32_RM32_IMM32);
        tier1_select_append(&records, (X86Instruction){ .form = form, .reg = dst, .rm = X86_REGISTER_RSP, .mode = BUSTER_X86_MEMORY_BASE, .immediate = small ? (int8_t)imm : (int32_t)imm });
        if (pattern->sign_result)
        {
            tier1_select_append(&records, tier1_select_register_record(X86_FORM_MOVSXD_R64_RM32, dst, dst));
        }
    }
    else if (rule == TIER1_RULE_COPY || rule == TIER1_RULE_TRUNCATE || rule == TIER1_RULE_ZERO_EXTEND || rule == TIER1_RULE_SIGN_EXTEND)
    {
        for (uint32_t r = 0; r < pattern->nops; r += 1)
        {
            tier1_select_append(&records, (X86Instruction){ .form = X86_FORM_NOP });
        }
        uint16_t form = X86_FORM_NONE;
        if (rule == TIER1_RULE_COPY)
        {
            form = width == 8 ? X86_FORM_MOV_R64_RM64 : X86_FORM_MOV_R32_RM32;
        }
        else if (rule == TIER1_RULE_TRUNCATE || rule == TIER1_RULE_ZERO_EXTEND)
        {
            const uint32_t sw = rule == TIER1_RULE_TRUNCATE ? width : pattern->source_width;
            form = sw == 1 ? X86_FORM_MOVZX_R32_RM8 : sw == 2 ? X86_FORM_MOVZX_R32_RM16 : X86_FORM_MOV_R32_RM32;
        }
        else
        {
            const uint32_t sw = pattern->source_width;
            form = sw == 4 ? X86_FORM_MOVSXD_R64_RM32 : sw == 2 ? (width == 8 ? X86_FORM_MOVSX_R64_RM16 : X86_FORM_MOVSX_R32_RM16) : (width == 8 ? X86_FORM_MOVSX_R64_RM8 : X86_FORM_MOVSX_R32_RM8);
        }
        tier1_select_append(&records, (X86Instruction){ .form = form, .reg = dst, .rm = X86_REGISTER_RSP, .mode = BUSTER_X86_MEMORY_BASE });
        if (rule == TIER1_RULE_SIGN_EXTEND && width == 2)
        {
            tier1_select_append(&records, tier1_select_register_record(X86_FORM_MOVZX_R32_RM16, dst, dst));
        }
        if (pattern->sign_result)
        {
            tier1_select_append(&records, tier1_select_register_record(X86_FORM_MOVSXD_R64_RM32, dst, dst));
        }
    }
    else
    {
        Tier1SelectHoles holes = tier1_select_holes(s->plan, s->registers, node);
        holes.vex = s->holes.vex;
        holes.sse = s->holes.sse;
        holes.avx2 = s->holes.avx2;
        holes.unsigned_dword_memory_forms = s->holes.unsigned_dword_memory_forms;
        holes.unsigned_i64_float_forms = s->holes.unsigned_i64_float_forms;
        holes.opmask = s->holes.opmask;
        holes.memory = (X86Instruction){ .rm = X86_REGISTER_RSP, .mode = BUSTER_X86_MEMORY_BASE };
        if (rule == TIER1_RULE_REGISTER)
        {
            holes.rule = TIER1_RULE_LOAD_OPERAND;
            if (folded_slot == 0u)
            {
                holes.left = holes.right;
            }
        }
        else if (rule == TIER1_RULE_COMPARE || rule == TIER1_RULE_COMPARE_IMMEDIATE || rule == TIER1_RULE_BRANCH_COMPARE || rule == TIER1_RULE_SELECT_COMPARE)
        {
            holes.compare_memory = true;
            if (!pattern->compare_immediate && folded_slot == 0u)
            {
                holes.left = holes.right;
                holes.condition = tier1_sweep_reverse_condition(holes.condition);
            }
        }
        else if (rule == TIER1_RULE_FLOAT_BINARY)
        {
            holes.rule = TIER1_RULE_FLOAT_LOAD_OPERAND;
            if (folded_slot == 0u)
            {
                holes.left = holes.right;
            }
        }
        else if (rule == TIER1_RULE_FLOAT_COMPARE || rule == TIER1_RULE_FLOAT_BRANCH_COMPARE || rule == TIER1_RULE_FLOAT_SELECT_COMPARE)
        {
            holes.compare_memory = true;
        }
        else if (rule == TIER1_RULE_FLOAT_CONVERT)
        {
            holes.rule = TIER1_RULE_FLOAT_CONVERT_LOAD;
            holes.condition = holes.scale;
        }
        else if (rule == TIER1_RULE_FLOAT_FMA)
        {
            holes.rule = TIER1_RULE_FLOAT_FMA_LOAD;
            holes.condition = 0;
            holes.right = holes.third;
        }
        records = tier1_select_expand(&holes);
    }
    if (records.overflowed)
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, node);
    }
    return records;
}

// The first `count` of a node's records into the buffer, with its reference, its frame place's patches and its
// immediate's request.
static void tier1_sweep_write(Tier1Sweep* s, const Tier1SelectRecords* records, uint32_t count, const LinkReference* reference, bool referenced, uint32_t patch_kind, uint32_t patch_index)
{
    const uint32_t first = s->buffer.count;
    Tier1EmitResult* emitted = s->emitted;
    if (referenced && reference->instruction < count)
    {
        if (emitted->reference_count < emitted->reference_capacity)
        {
            emitted->references[emitted->reference_count] = *reference;
            emitted->references[emitted->reference_count].instruction += first;
            emitted->reference_count += 1;
        }
        else
        {
            BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_MEMORY, BUSTER_IR_NONE);
        }
    }
    for (uint32_t r = 0; r < count; r += 1)
    {
        const X86Instruction record = records->records[r];
        tier1_sweep_append(s, record);
        const bool based = (record.mode & BUSTER_X86_MODE_MEMORY) != 0 && (record.mode & BUSTER_X86_MODE_RIP) == 0 && record.rm == X86_REGISTER_RSP;
        if (patch_index != BUSTER_IR_NONE && based)
        {
            tier1_sweep_patch(s, first + r, patch_kind, patch_index);
        }
    }
    if (s->error == TIER1_EMIT_OK && records->requested && records->request < count)
    {
        tier1_select_requests_add(&s->requests, records, first, s->buffer.records);
    }
}

static void tier1_sweep_node_records_folded(Tier1Sweep* s, uint32_t node, bool folded, uint32_t folded_value, uint32_t folded_slot)
{
    LinkReference reference = { 0 };
    bool referenced = false;
    uint32_t patch_kind = BUSTER_TIER1_SWEEP_PATCH_OBJECT;
    uint32_t patch_index = BUSTER_IR_NONE;
    const Tier1SelectRecords records = folded ? tier1_sweep_expand_folded(s, node, folded_value, folded_slot, &patch_kind, &patch_index) :
                                                tier1_sweep_expand(s, node, &reference, &referenced, &patch_index);
    tier1_sweep_write(s, &records, records.count, &reference, referenced, patch_kind, patch_index);
}

static void tier1_sweep_node_records(Tier1Sweep* s, uint32_t node)
{
    tier1_sweep_node_records_folded(s, node, false, BUSTER_IR_NONE, BUSTER_IR_NONE);
}

// `value` into register `location`, which the caller holds for it or lends: its recomputation, its chain's root first
// and each link after in the same register, or its slot's load.
static void tier1_sweep_load(Tier1Sweep* s, uint32_t value, uint32_t location)
{
    if ((s->flags[value] & BUSTER_TIER1_SWEEP_RECOMPUTED) != 0)
    {
        uint32_t chain[BUSTER_TIER1_SWEEP_CHAIN + 1];
        uint8_t kept[BUSTER_TIER1_SWEEP_CHAIN + 1];
        uint32_t length = 0;
        for (uint32_t node = value; node != BUSTER_IR_NONE && length <= BUSTER_TIER1_SWEEP_CHAIN; node = tier1_sweep_link(s->plan, node))
        {
            chain[length] = node;
            kept[length] = s->registers[node];
            s->registers[node] = (uint8_t)location;
            length += 1;
        }
        for (uint32_t k = length; k > 0; k -= 1)
        {
            tier1_sweep_node_records(s, chain[k - 1]);
        }
        for (uint32_t k = 0; k < length; k += 1)
        {
            s->registers[chain[k]] = kept[k];
        }
        s->emitted->rematerializations += 1;
    }
    else if ((s->flags[value] & BUSTER_TIER1_SWEEP_SPILLED) != 0)
    {
        tier1_sweep_memory(s, location >= 32 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL, location, true, BUSTER_TIER1_SWEEP_PATCH_SLOT, s->home[value]);
        s->emitted->spill_loads += 1;
    }
    else
    {
        // A value out of its register that nothing saved: the sweep's own error.
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, value);
    }
}

// `value` in a register outside `pinned`, loaded where it isn't in one, into `wanted` where that is free. Returns its
// location.
static uint32_t tier1_sweep_ensure(Tier1Sweep* s, uint32_t value, uint64_t pinned, uint32_t wanted)
{
    uint32_t location = s->registers[value];
    if (location == UINT8_MAX)
    {
        // A value that was put out and is read again has its slot, so another call costs it a load and no store: it
        // takes a callee-saved register where the frame saves a free one already, and none for its own sake.
        const uint32_t cls = (s->flags[value] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL;
        const bool crosses = (s->flags[value] & (BUSTER_TIER1_SWEEP_CROSSES | BUSTER_TIER1_SWEEP_RECOMPUTED)) == BUSTER_TIER1_SWEEP_CROSSES &&
                             ((s->callee & s->used_callee & ~s->held & ~pinned) != 0 || (s->off & BUSTER_TIER1_SWEEP_OFF_WEIGHTS) != 0);
        uint32_t desired = wanted;
        if (desired == BUSTER_TIER1_SWEEP_NONE && cls == BUSTER_TIER1_SWEEP_GENERAL && s->resident_reg[value] == BUSTER_TIER1_SWEEP_RESIDENT_CAND)
        {
            const uint64_t rf = s->allocatable & (uint64_t)BUSTER_TIER1_EMIT_CFG_RESIDENT & ~s->held & ~pinned;
            if (rf != 0)
            {
                desired = (uint32_t)__builtin_ctzll(rf);
            }
        }
        const uint64_t avoid = cls == BUSTER_TIER1_SWEEP_GENERAL && s->resident_reg[value] == UINT8_MAX ? s->resident_mask : 0u;
        location = tier1_sweep_choose_avoid(s, cls, pinned, crosses, desired, avoid);
        tier1_sweep_load(s, value, location);
        tier1_sweep_hold(s, location, value);
    }
    return location;
}

// Preferred register when reloading a spilled value from its slot: assigned resident register, direct hint at
// current node, phi's target register, or an already-set single-successor entry slot.
static uint32_t tier1_sweep_reload_wanted(const Tier1Sweep* s, uint32_t value)
{
    uint32_t wanted = BUSTER_TIER1_SWEEP_NONE;
    if (s->resident_reg[value] < 16u)
    {
        wanted = s->resident_reg[value];
    }
    else if (s->hint_at[value] == s->next_use[value] && s->next_use[value] != BUSTER_TIER1_SWEEP_DEAD && s->hint[value] < BUSTER_TIER1_SWEEP_LOCATIONS)
    {
        wanted = s->hint[value];
    }
    else if (s->has_phis && (s->off & BUSTER_TIER1_SWEEP_OFF_PHI_HINTS) == 0 && s->phi_of[value] != BUSTER_TIER1_SWEEP_NONE &&
             s->phi_register[s->phi_of[value]] < BUSTER_TIER1_SWEEP_LOCATIONS)
    {
        wanted = s->phi_register[s->phi_of[value]];
    }
    else if (s->cfg->successor_offsets[s->block + 1] - s->cfg->successor_offsets[s->block] == 1u)
    {
        const uint32_t succ = s->cfg->successors[s->cfg->successor_offsets[s->block]];
        if (succ < s->blocks && s->entry_set[succ] != 0)
        {
            const uint32_t* entry = s->entry + (uint64_t)succ * BUSTER_TIER1_SWEEP_LOCATIONS;
            for (uint64_t left = s->entry_held[succ]; wanted == BUSTER_TIER1_SWEEP_NONE && left != 0; left &= left - 1)
            {
                const uint32_t loc = (uint32_t)__builtin_ctzll(left);
                if (entry[loc] == value)
                {
                    wanted = loc;
                }
            }
        }
    }
    return wanted;
}

// Node `node`'s operands into registers, pinned together, skipping `skip_value` when folded as [rsp + disp]. Returns their locations' mask.
static uint64_t tier1_sweep_operands_except(Tier1Sweep* s, uint32_t node, uint32_t skip_value)
{
    const Tier1SelectPlan* plan = s->plan;
    const uint32_t first = plan->effective_use_offsets[node];
    const uint32_t end = plan->effective_use_offsets[node + 1];
    uint64_t pinned = 0;
    for (uint32_t u = first; u < end; u += 1)
    {
        const uint32_t value = plan->effective_use_values[u];
        pinned |= value != skip_value && value < s->count && s->registers[value] != UINT8_MAX ? UINT64_C(1) << s->registers[value] : 0;
    }
    for (uint32_t u = first; u < end; u += 1)
    {
        const uint32_t value = plan->effective_use_values[u];
        if (value != skip_value && value < s->count)
        {
            const uint32_t wanted = s->registers[value] == UINT8_MAX ? tier1_sweep_reload_wanted(s, value) : BUSTER_TIER1_SWEEP_NONE;
            pinned |= UINT64_C(1) << tier1_sweep_ensure(s, value, pinned, wanted);
        }
    }
    return pinned;
}

static uint64_t tier1_sweep_operands(Tier1Sweep* s, uint32_t node)
{
    return tier1_sweep_operands_except(s, node, BUSTER_IR_NONE);
}

// After node `node` read its operands: each one's next use, and the registers of those that die here freed for the
// node's result, which may take one. Their locations stay readable until tier1_sweep_retire.
static void tier1_sweep_advance(Tier1Sweep* s, uint32_t node)
{
    const Tier1SelectPlan* plan = s->plan;
    const uint32_t first = plan->effective_use_offsets[node];
    const uint32_t end = plan->effective_use_offsets[node + 1];
    for (uint32_t u = first; u < end; u += 1)
    {
        const uint32_t value = plan->effective_use_values[u];
        if (value < s->count)
        {
            s->next_use[value] = s->use_next[u];
        }
    }
    for (uint32_t u = first; u < end; u += 1)
    {
        const uint32_t value = plan->effective_use_values[u];
        const uint32_t location = value < s->count ? s->registers[value] : UINT8_MAX;
        if (location != UINT8_MAX && s->next_use[value] == BUSTER_TIER1_SWEEP_DEAD && s->owner[location] == value)
        {
            s->owner[location] = BUSTER_TIER1_SWEEP_NONE;
            s->held &= ~(UINT64_C(1) << location);
        }
    }
}

// After node `node`'s records: its dead operands are in no register.
static void tier1_sweep_retire(Tier1Sweep* s, uint32_t node)
{
    const Tier1SelectPlan* plan = s->plan;
    for (uint32_t u = plan->effective_use_offsets[node]; u < plan->effective_use_offsets[node + 1]; u += 1)
    {
        const uint32_t value = plan->effective_use_values[u];
        if (value < s->count && s->next_use[value] == BUSTER_TIER1_SWEEP_DEAD)
        {
            s->registers[value] = UINT8_MAX;
        }
    }
}

// Node `node`'s value is in `location` from here: its holder, where its store would go, and its first use.
static void tier1_sweep_defined(Tier1Sweep* s, uint32_t node, uint32_t location)
{
    const bool written = s->buffer.count > s->block_first[s->block];
    tier1_sweep_hold(s, location, node);
    s->def_register[node] = (uint8_t)location;
    s->anchor[node] = written ? BUSTER_TIER1_SWEEP_ANCHOR_AFTER << BUSTER_TIER1_SWEEP_ANCHOR_SHIFT | (s->buffer.count - 1) : BUSTER_TIER1_SWEEP_ANCHOR_BLOCK << BUSTER_TIER1_SWEEP_ANCHOR_SHIFT | s->block;
    s->next_use[node] = s->def_next[node];
    const uint32_t phi = s->has_phis && (s->off & BUSTER_TIER1_SWEEP_OFF_PHI_HINTS) == 0 ? s->phi_of[node] : BUSTER_TIER1_SWEEP_NONE;
    if (phi != BUSTER_TIER1_SWEEP_NONE)
    {
        const uint32_t web = s->phi_web[node];
        if (web != BUSTER_TIER1_SWEEP_NONE && s->phi_register[phi] == UINT8_MAX && s->web_reg[web] == UINT8_MAX &&
            s->loop_depth[s->cfg->instruction_blocks[phi]] <= s->loop_depth[s->block])
        {
            s->web_reg[web] = (uint8_t)location;
        }
    }
    if (s->def_next[node] == BUSTER_TIER1_SWEEP_DEAD)
    {
        tier1_sweep_release(s, location);
    }
}

// A callee-saved register for `value`, which asks for one where none is free, from the holder outside `excluded` whose
// uses weigh least, where the value's weigh BUSTER_TIER1_SWEEP_STEAL_WEIGHT times as much (a holder no call is inside
// the range of weighs nothing): the holder moves to a free register the calls clobber outside `read` (the registers
// the node being defined reads), or to its slot. BUSTER_TIER1_SWEEP_NONE where no holder gives way.
static uint32_t tier1_sweep_steal(Tier1Sweep* s, uint32_t value, uint64_t excluded, uint64_t read)
{
    uint32_t chosen = BUSTER_TIER1_SWEEP_NONE;
    float least = 0;
    for (uint64_t left = s->callee & s->allocatable & s->held & ~excluded; left != 0; left &= left - 1)
    {
        const uint32_t location = (uint32_t)__builtin_ctzll(left);
        const uint32_t holder = s->owner[location];
        const float weight = (s->flags[holder] & BUSTER_TIER1_SWEEP_CROSSES) != 0 ? s->weight[holder] : 0;
        if (chosen == BUSTER_TIER1_SWEEP_NONE || weight < least)
        {
            chosen = location;
            least = weight;
        }
    }
    if (chosen != BUSTER_TIER1_SWEEP_NONE && s->weight[value] > BUSTER_TIER1_SWEEP_STEAL_WEIGHT * least)
    {
        const uint32_t holder = s->owner[chosen];
        // The holder's new register is written before the node's records: none the node still reads, a dying operand's
        // among them, which no value holds any more.
        const uint64_t free = s->allocatable & tier1_sweep_class_mask(BUSTER_TIER1_SWEEP_GENERAL) & ~s->callee & ~s->held & ~excluded & ~read;
        if (free != 0)
        {
            const uint32_t destination = (uint32_t)__builtin_ctzll(free);
            tier1_sweep_append(s, tier1_emit_move(chosen, destination, 8));
            tier1_sweep_release(s, chosen);
            tier1_sweep_hold(s, destination, holder);
        }
        else
        {
            tier1_sweep_evict(s, chosen);
        }
    }
    else
    {
        chosen = BUSTER_TIER1_SWEEP_NONE;
    }
    return chosen;
}

// The register node `node`'s result takes, its dead operands' registers free already (tier1_sweep_advance): `hint`,
// `phi_register[phi_of]`, `web_reg[phi_web]`, a callee-saved register for a cross-call loop-header phi web,
// `preferred`, `web_hint[phi_web]`, else steal / tier1_sweep_choose_avoid outside `pinned` and `avoided`.
static uint32_t tier1_sweep_destination(Tier1Sweep* s, uint32_t node, uint32_t preferred, uint64_t pinned, uint64_t avoided)
{
    const uint32_t class = (s->flags[node] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL;
    const bool crosses = tier1_sweep_keeps(s, node, 0);
    const uint64_t usable = s->allocatable & tier1_sweep_class_mask(class) & ~avoided;
    const bool no_callee = (s->callee & s->allocatable) == 0 || class == BUSTER_TIER1_SWEEP_VECTOR;
    const uint32_t hint = s->hint_at[node] == s->def_next[node] && s->def_next[node] != BUSTER_TIER1_SWEEP_DEAD ? s->hint[node] : UINT8_MAX;
    const bool hinted = hint < BUSTER_TIER1_SWEEP_LOCATIONS && s->owner[hint] == BUSTER_TIER1_SWEEP_NONE && (usable >> hint & 1) != 0 &&
                        (!crosses || (s->callee >> hint & 1) != 0 || no_callee);
    const uint32_t phi_target = s->has_phis && (s->off & BUSTER_TIER1_SWEEP_OFF_PHI_HINTS) == 0 ? s->phi_of[node] : BUSTER_TIER1_SWEEP_NONE;
    const uint32_t exact_phi = phi_target != BUSTER_TIER1_SWEEP_NONE ? s->phi_register[phi_target] : UINT8_MAX;
    const uint32_t web = phi_target != BUSTER_TIER1_SWEEP_NONE ? s->phi_web[node] : BUSTER_TIER1_SWEEP_NONE;
    const uint32_t joined = web != BUSTER_TIER1_SWEEP_NONE ? s->web_reg[web] : UINT8_MAX;
    const uint32_t whint = web != BUSTER_TIER1_SWEEP_NONE ? s->web_hint[web] : UINT8_MAX;
    const bool exact_ok = !hinted && exact_phi < BUSTER_TIER1_SWEEP_LOCATIONS && s->owner[exact_phi] == BUSTER_TIER1_SWEEP_NONE && (usable >> exact_phi & 1) != 0 &&
                          (!crosses || (s->callee >> exact_phi & 1) != 0 || no_callee);
    const bool joins = !hinted && !exact_ok && joined < BUSTER_TIER1_SWEEP_LOCATIONS && s->owner[joined] == BUSTER_TIER1_SWEEP_NONE && (usable >> joined & 1) != 0 &&
                       (!crosses || (s->callee >> joined & 1) != 0 || no_callee);
    const uint32_t phi_block = phi_target != BUSTER_TIER1_SWEEP_NONE ? s->cfg->instruction_blocks[phi_target] : BUSTER_TIER1_SWEEP_NONE;
    const bool loop_callee_web = !hinted && !exact_ok && !joins && !crosses && class == BUSTER_TIER1_SWEEP_GENERAL &&
                                 phi_block != BUSTER_TIER1_SWEEP_NONE && s->loop_end[phi_block] != 0 && s->entry_set[phi_block] == 0 &&
                                 exact_phi == UINT8_MAX && joined == UINT8_MAX &&
                                 (s->cfg->predecessor_offsets[phi_block + 1] - s->cfg->predecessor_offsets[phi_block]) == 2u &&
                                 (s->flags[phi_target] & BUSTER_TIER1_SWEEP_CROSSES) != 0 &&
                                 (s->weight[phi_target] > BUSTER_TIER1_SWEEP_SAVE_WEIGHT || (s->static_calls[phi_target] >= 2u && s->static_reads[phi_target] >= 3u));
    const bool prefd_callee = preferred < BUSTER_TIER1_SWEEP_LOCATIONS && s->owner[preferred] == BUSTER_TIER1_SWEEP_NONE && (usable >> preferred & 1) != 0 &&
                              (s->callee >> preferred & 1) != 0;
    const uint64_t loop_paid = loop_callee_web && !prefd_callee ? (s->callee & s->used_callee & usable & ~s->held) : 0u;
    const uint64_t loop_any = loop_callee_web && !prefd_callee && loop_paid == 0 ? (s->callee & usable & ~s->held) : 0u;
    const uint32_t loop_pick = loop_paid != 0 ? (uint32_t)__builtin_ctzll(loop_paid) : loop_any != 0 ? (uint32_t)__builtin_ctzll(loop_any) : BUSTER_TIER1_SWEEP_NONE;
    const bool prefd = !hinted && !exact_ok && !joins && loop_pick == BUSTER_TIER1_SWEEP_NONE &&
                       preferred < BUSTER_TIER1_SWEEP_LOCATIONS && s->owner[preferred] == BUSTER_TIER1_SWEEP_NONE && (usable >> preferred & 1) != 0 &&
                       (!crosses || (s->callee >> preferred & 1) != 0 || no_callee);
    const bool whinted = !hinted && !exact_ok && !joins && loop_pick == BUSTER_TIER1_SWEEP_NONE && !prefd &&
                         whint < BUSTER_TIER1_SWEEP_LOCATIONS && s->owner[whint] == BUSTER_TIER1_SWEEP_NONE && (usable >> whint & 1) != 0 &&
                         (!crosses || (s->callee >> whint & 1) != 0 || no_callee);
    uint64_t soft_avoid = 0;
    if (class == BUSTER_TIER1_SWEEP_GENERAL)
    {
        soft_avoid |= s->resident_mask;
        const uint8_t avoid_bits = s->avoid_fixed[node] | (phi_target != BUSTER_TIER1_SWEEP_NONE ? s->avoid_fixed[phi_target] : 0u);
        soft_avoid |= (avoid_bits & 1u) != 0 ? (UINT64_C(1) << X86_REGISTER_RCX) : 0u;
        soft_avoid |= (avoid_bits & 2u) != 0 ? ((UINT64_C(1) << X86_REGISTER_RAX) | (UINT64_C(1) << X86_REGISTER_RDX)) : 0u;
        if (phi_block != BUSTER_TIER1_SWEEP_NONE && s->loop_end[phi_block] != 0 && s->entry_set[phi_block] == 0)
        {
            soft_avoid |= (UINT64_C(1) << X86_REGISTER_RAX) | (UINT64_C(1) << X86_REGISTER_RCX) | (UINT64_C(1) << X86_REGISTER_RDX) |
                          (UINT64_C(1) << X86_REGISTER_RSI) | (UINT64_C(1) << X86_REGISTER_RDI);
        }
    }
    const uint32_t late_hint = s->hint[node];
    const bool late_hinted = !hinted && !exact_ok && !joins && loop_pick == BUSTER_TIER1_SWEEP_NONE && !prefd && !whinted &&
                             late_hint < BUSTER_TIER1_SWEEP_LOCATIONS && s->owner[late_hint] == BUSTER_TIER1_SWEEP_NONE &&
                             (usable >> late_hint & 1) != 0 && (soft_avoid >> late_hint & 1) == 0 &&
                             (!crosses || (s->callee >> late_hint & 1) != 0 || no_callee);
    const uint32_t picked = hinted ? hint : exact_ok ? exact_phi : joins ? joined : loop_pick != BUSTER_TIER1_SWEEP_NONE ? loop_pick : prefd ? preferred : whinted ? whint : late_hinted ? late_hint : BUSTER_TIER1_SWEEP_NONE;
    const uint64_t live = pinned & s->held;
    const bool taken = picked == BUSTER_TIER1_SWEEP_NONE && crosses && class == BUSTER_TIER1_SWEEP_GENERAL && (s->callee & usable & ~s->held & ~live) == 0 && (s->off & BUSTER_TIER1_SWEEP_OFF_STEAL) == 0;
    const uint32_t stolen = taken ? tier1_sweep_steal(s, node, live | avoided, pinned) : BUSTER_TIER1_SWEEP_NONE;
    return picked != BUSTER_TIER1_SWEEP_NONE ? picked : stolen != BUSTER_TIER1_SWEEP_NONE ? stolen : tier1_sweep_choose_avoid(s, class, live | avoided, crosses, BUSTER_TIER1_SWEEP_NONE, soft_avoid);
}

static uint32_t tier1_sweep_tie_reg(const Tier1Sweep* s, uint32_t node, uint32_t operand)
{
    uint32_t reg = BUSTER_TIER1_SWEEP_NONE;
    if (operand < s->count && s->next_use[operand] == BUSTER_TIER1_SWEEP_DEAD &&
        ((s->flags[operand] ^ s->flags[node]) & BUSTER_TIER1_SWEEP_FLOAT) == 0 &&
        s->registers[operand] < BUSTER_TIER1_SWEEP_LOCATIONS && s->owner[s->registers[operand]] == BUSTER_TIER1_SWEEP_NONE)
    {
        reg = s->registers[operand];
    }
    return reg;
}

static uint32_t tier1_sweep_preferred_tie(const Tier1Sweep* s, uint32_t node)
{
    const Tier1SelectPattern* pattern = &s->plan->patterns[node];
    uint32_t t1 = BUSTER_IR_NONE;
    uint32_t t2 = BUSTER_IR_NONE;
    tier1_select_ties(s->plan, node, &t1, &t2);
    uint32_t cands[3] = { tier1_sweep_tie_reg(s, node, t1), tier1_sweep_tie_reg(s, node, t2), BUSTER_TIER1_SWEEP_NONE };
    if (pattern->rule == TIER1_RULE_FLOAT_FMA)
    {
        cands[0] = tier1_sweep_tie_reg(s, node, pattern->values[1]);
        cands[1] = tier1_sweep_tie_reg(s, node, pattern->values[2]);
        cands[2] = tier1_sweep_tie_reg(s, node, pattern->values[0]);
    }
    else if (pattern->rule == TIER1_RULE_FLOAT_FMA_LOAD)
    {
        cands[0] = tier1_sweep_tie_reg(s, node, pattern->values[1]);
        cands[1] = tier1_sweep_tie_reg(s, node, pattern->values[0]);
    }
    const bool crosses = tier1_sweep_keeps(s, node, 0);
    const uint32_t class = (s->flags[node] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL;
    const uint32_t web = s->has_phis && (s->off & BUSTER_TIER1_SWEEP_OFF_PHI_HINTS) == 0 ? s->phi_web[node] : BUSTER_TIER1_SWEEP_NONE;
    const uint32_t wreg = web != BUSTER_TIER1_SWEEP_NONE ? s->web_reg[web] : UINT8_MAX;
    uint32_t best = BUSTER_TIER1_SWEEP_NONE;
    uint32_t best_score = 0;
    for (uint32_t k = 0; k < 3u; k += 1)
    {
        const uint32_t r = cands[k];
        if (r < BUSTER_TIER1_SWEEP_LOCATIONS)
        {
            uint32_t score = 1u;
            if (class == BUSTER_TIER1_SWEEP_GENERAL)
            {
                const bool is_callee = (s->callee >> r & 1) != 0;
                if (crosses)
                {
                    score = is_callee ? (r == wreg ? 4u : 3u) : 1u;
                }
                else
                {
                    score = r == wreg ? 4u : !is_callee ? 3u : 2u;
                }
            }
            else if (r == wreg)
            {
                score = 3u;
            }
            if (score > best_score)
            {
                best = r;
                best_score = score;
            }
        }
    }
    return best;
}

// An ordinary node: its operands (folding one spilled operand when beneficial), its result's register and its records.
static void tier1_sweep_node(Tier1Sweep* s, uint32_t node)
{
    const bool value = (s->flags[node] & BUSTER_TIER1_SWEEP_VALUE) != 0;
    uint32_t folded_value = BUSTER_IR_NONE;
    uint32_t folded_slot = BUSTER_IR_NONE;
    const bool folded = tier1_sweep_fold_operand(s, node, &folded_value, &folded_slot);
    const uint64_t pinned = tier1_sweep_operands_except(s, node, folded_value);
    tier1_sweep_advance(s, node);
    uint32_t destination = BUSTER_TIER1_SWEEP_NONE;
    if (value)
    {
        const uint32_t preferred = tier1_sweep_preferred_tie(s, node);
        destination = tier1_sweep_destination(s, node, preferred, pinned, 0);
        s->registers[node] = (uint8_t)destination;
    }
    tier1_sweep_node_records_folded(s, node, folded, folded_value, folded_slot);
    tier1_sweep_retire(s, node);
    if (value)
    {
        tier1_sweep_defined(s, node, destination);
    }
    if (s->function->op[node] == IR_RET)
    {
        const bool returned = s->buffer.count != 0 && s->buffer.records[s->buffer.count - 1].form == X86_FORM_RET && s->exit_count < s->exit_capacity;
        if (returned)
        {
            s->exits[s->exit_count] = s->buffer.count - 1;
            s->exit_count += 1;
        }
        else
        {
            BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, node);
        }
    }
}

// A node whose rule takes x86's fixed registers (tier1_select_fixed): every other value in them leaves first, into
// its slot, and an operand in one that lives past the node leaves after it.
static void tier1_sweep_fixed(Tier1Sweep* s, uint32_t node)
{
    const Tier1SelectPattern* pattern = &s->plan->patterns[node];
    const uint32_t fixed = tier1_select_fixed_registers(pattern->rule) & 0xffffu & ~(1u << BUSTER_TIER1_SELECT_SCRATCH);
    const uint32_t reader = tier1_select_fixed_reader(pattern);
    uint64_t pinned = tier1_sweep_operands(s, node);
    tier1_sweep_advance(s, node);
    // The holders of the fixed registers that live past the node: move to a free register if available, else spill now.
    const bool divides = pattern->rule == TIER1_RULE_DIVIDE;
    const uint32_t left_value = pattern->values[0];
    uint32_t deferred_holder = BUSTER_TIER1_SWEEP_NONE;
    uint32_t deferred_dest = BUSTER_TIER1_SWEEP_NONE;
    // A shift's result stays out of rcx, which its count takes.
    uint64_t avoided = pattern->rule == TIER1_RULE_SHIFT ? UINT64_C(1) << X86_REGISTER_RCX : 0;
    uint32_t leaving = 0;
    uint32_t holders[16];
    for (uint32_t left = fixed; left != 0; left &= left - 1)
    {
        const uint32_t location = (uint32_t)__builtin_ctz(left);
        const uint32_t holder = s->owner[location];
        const bool kept = holder != BUSTER_TIER1_SWEEP_NONE && holder == reader && location == X86_REGISTER_RCX;
        if (holder != BUSTER_TIER1_SWEEP_NONE && !kept)
        {
            const uint64_t free_regs = s->allocatable & tier1_sweep_class_mask(BUSTER_TIER1_SWEEP_GENERAL) & ~s->held & ~(uint64_t)fixed & ~pinned;
            if (free_regs != 0)
            {
                const uint64_t paid_c = (s->flags[holder] & BUSTER_TIER1_SWEEP_CROSSES) != 0 ? (free_regs & s->callee & s->used_callee) : 0u;
                const uint64_t caller_f = free_regs & ~s->callee;
                const uint32_t dest = paid_c != 0 ? (uint32_t)__builtin_ctzll(paid_c) : caller_f != 0 ? (uint32_t)__builtin_ctzll(caller_f) : (uint32_t)__builtin_ctzll(free_regs);
                tier1_sweep_append(s, tier1_emit_move(location, dest, 8));
                if (divides && location == X86_REGISTER_RAX && holder == left_value && pattern->values[1] != holder)
                {
                    s->owner[location] = BUSTER_TIER1_SWEEP_NONE;
                    s->held &= ~(UINT64_C(1) << location);
                    deferred_holder = holder;
                    deferred_dest = dest;
                    avoided |= UINT64_C(1) << dest;
                }
                else
                {
                    tier1_sweep_release(s, location);
                    tier1_sweep_hold(s, dest, holder);
                }
                pinned |= UINT64_C(1) << dest;
            }
            else
            {
                tier1_sweep_save(s, holder);
                s->owner[location] = BUSTER_TIER1_SWEEP_NONE;
                s->held &= ~(UINT64_C(1) << location);
                holders[location] = holder;
                leaving |= 1u << location;
            }
        }
    }
    const uint32_t natural = divides ? ((pattern->immediate & 2) != 0 ? X86_REGISTER_RDX : X86_REGISTER_RAX) : BUSTER_TIER1_SWEEP_NONE;
    const uint32_t reused = left_value < s->count && s->next_use[left_value] == BUSTER_TIER1_SWEEP_DEAD && s->registers[left_value] != X86_REGISTER_RCX ? s->registers[left_value] : BUSTER_TIER1_SWEEP_NONE;
    const uint32_t destination = tier1_sweep_destination(s, node, divides ? natural : reused, pinned, avoided);
    s->registers[node] = (uint8_t)destination;
    Tier1SelectHoles holes = tier1_select_holes(s->plan, s->registers, node);
    holes.unsigned_dword_memory_forms = s->holes.unsigned_dword_memory_forms;
    holes.unsigned_i64_float_forms = s->holes.unsigned_i64_float_forms;
    holes.vex = s->holes.vex;
    holes.sse = s->holes.sse;
    holes.avx2 = s->holes.avx2;
    X86Instruction records[BUSTER_TIER1_SELECT_FIXED_RECORDS];
    const uint32_t count = tier1_select_fixed(&holes, records);
    if (count == 0)
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, node);
    }
    for (uint32_t r = 0; r < count; r += 1)
    {
        tier1_sweep_append(s, records[r]);
    }
    tier1_sweep_retire(s, node);
    if (deferred_holder != BUSTER_TIER1_SWEEP_NONE)
    {
        tier1_sweep_hold(s, deferred_dest, deferred_holder);
    }
    // The values the sequence wrote over are in their slots alone.
    for (uint32_t left = leaving; left != 0; left &= left - 1)
    {
        const uint32_t location = (uint32_t)__builtin_ctz(left);
        if (s->registers[holders[location]] == location)
        {
            s->registers[holders[location]] = UINT8_MAX;
        }
    }
    tier1_sweep_defined(s, node, destination);
}

// A call of a function: its stack arguments stored from wherever they are, its register arguments (and an indirect
// call's callee) in registers, then every value that lives past it out of the caller-saved registers, and the
// existing sequence (tier1_emit_call): the arguments' parallel move, a variadic call's al, the call with its reference,
// and the result into its register.
static void tier1_sweep_call(Tier1Sweep* s, uint32_t node)
{
    const IrFunction* function = s->function;
    const Tier1SelectPlan* plan = s->plan;
    const IrCall* call = &function->calls[function->b[node]];
    const uint32_t first = plan->effective_use_offsets[node];
    const uint32_t uses = plan->effective_use_offsets[node + 1] - first;
    const uint32_t arguments = call->argument_count;
    uint32_t argument_registers[BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 2] = { 0 };
    uint8_t stacked[BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 2] = { 0 };
    uint8_t deferred[BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 2] = { 0 };
    uint8_t kinds[BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 2] = { 0 };
    uint8_t indices[BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 2] = { 0 };
    Tier1SelectPlaces places = { 0 };
    uint64_t pinned = 0;
    if (uses > BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 2 || uses < arguments)
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_UNSUPPORTED, node);
    }
    for (uint32_t a = 0; s->error == TIER1_EMIT_OK && a < uses; a += 1)
    {
        const uint32_t value = plan->effective_use_values[first + a];
        const Tier1SelectPlace place = a < arguments ? tier1_select_argument_place(function, call, a, &places) : (Tier1SelectPlace){ .kind = BUSTER_TIER1_PLACE_GENERAL };
        stacked[a] = place.kind == BUSTER_TIER1_PLACE_STACK;
        kinds[a] = place.kind;
        indices[a] = place.index;
        if (place.kind == BUSTER_TIER1_PLACE_AGGREGATE || value >= s->count)
        {
            BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_UNSUPPORTED, node);
        }
        else if (!stacked[a] && s->registers[value] != UINT8_MAX)
        {
            pinned |= UINT64_C(1) << s->registers[value];
        }
    }
    // The arguments past their classes' registers, each into its 8-byte slot of the outgoing area, at rsp.
    for (uint32_t a = 0; s->error == TIER1_EMIT_OK && a < uses; a += 1)
    {
        if (stacked[a] != 0)
        {
            const uint32_t value = plan->effective_use_values[first + a];
            const bool floating = (s->flags[value] & BUSTER_TIER1_SWEEP_FLOAT) != 0;
            uint32_t location = s->registers[value];
            if (location == UINT8_MAX)
            {
                location = floating ? 32 + BUSTER_TIER1_SELECT_FLOAT_SCRATCH : BUSTER_TIER1_SELECT_SCRATCH;
                tier1_sweep_load(s, value, location);
            }
            const uint32_t width = tier1_select_float_width(function->type[value]);
            const X86Instruction store = {
                .displacement = (int32_t)(BUSTER_ABI_SLOT_BYTES * indices[a]),
                .reg = (uint8_t)(location & 15),
                .rm = X86_REGISTER_RSP,
                .mode = BUSTER_X86_MEMORY_BASE,
                .form = floating ? tier1_select_float_forms(width)->store : X86_FORM_MOV_RM64_R64,
            };
            tier1_sweep_append(s, store);
            const uint32_t bytes = BUSTER_ABI_SLOT_BYTES * ((uint32_t)indices[a] + 1);
            s->outgoing_bytes = bytes > s->outgoing_bytes ? bytes : s->outgoing_bytes;
        }
    }
    for (uint32_t a = 0; s->error == TIER1_EMIT_OK && a < uses; a += 1)
    {
        if (stacked[a] == 0)
        {
            const uint32_t arg_value = plan->effective_use_values[first + a];
            if (a < arguments && s->registers[arg_value] == UINT8_MAX)
            {
                deferred[a] = 1u;
            }
            else
            {
                const Tier1SelectPlace place = { .kind = a < arguments ? kinds[a] : BUSTER_TIER1_PLACE_GENERAL, .index = indices[a] };
                const uint32_t wanted = a < arguments ? (place.kind == BUSTER_TIER1_PLACE_VECTOR ? 32u + place.index :
                                        place.index < BUSTER_ABI_INTEGER_ARGUMENTS ? tier1_select_parameter_registers[place.index] : BUSTER_TIER1_SWEEP_NONE) :
                                        function->op[node] == IR_CALL_INDIRECT && a == arguments ? (uint32_t)tier1_select_callee_register(function, call) : BUSTER_TIER1_SWEEP_NONE;
                const uint32_t location = tier1_sweep_ensure(s, arg_value, pinned, wanted);
                pinned |= UINT64_C(1) << location;
                argument_registers[a] = location;
            }
        }
    }
    tier1_sweep_advance(s, node);
    // Every other holder of a register the call clobbers lives past it: move to a paid callee-saved register (or a
    // fresh callee-saved one when unsaved and worth it), else into its slot, and out of the caller-saved register.
    for (uint64_t left = s->held & ~(uint64_t)BUSTER_TIER1_EMIT_CFG_CALLEE; left != 0; left &= left - 1)
    {
        const uint32_t loc = (uint32_t)__builtin_ctzll(left);
        const uint32_t holder = s->owner[loc];
        const bool keep = loc < 16 && holder != BUSTER_TIER1_SWEEP_NONE && (s->flags[holder] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0 &&
                          (!tier1_sweep_saved(s, holder) || s->next_use[holder] < BUSTER_TIER1_SWEEP_OUT_BASE);
        const uint64_t paid_callee = keep ? (s->callee & s->used_callee & s->allocatable & ~s->held & ~pinned) : 0u;
        const bool allow_fresh = keep && !tier1_sweep_saved(s, holder) &&
                                 (s->frequency[s->block] >= 1.0 || tier1_sweep_worth_callee(s, holder));
        const uint64_t free_callee = paid_callee != 0 ? paid_callee :
                                     allow_fresh ? (s->callee & s->allocatable & ~s->held & ~pinned) : 0u;
        if (free_callee != 0)
        {
            const uint32_t dest = (uint32_t)__builtin_ctzll(free_callee);
            tier1_sweep_append(s, tier1_emit_move(loc, dest, 8));
            tier1_sweep_release(s, loc);
            tier1_sweep_hold(s, dest, holder);
            for (uint32_t a = 0; a < uses; a += 1)
            {
                const bool exact_arg = a < arguments && kinds[a] == BUSTER_TIER1_PLACE_GENERAL &&
                                       indices[a] < BUSTER_ABI_INTEGER_ARGUMENTS && tier1_select_parameter_registers[indices[a]] == loc;
                if (stacked[a] == 0 && deferred[a] == 0 && argument_registers[a] == loc && !exact_arg)
                {
                    argument_registers[a] = dest;
                }
            }
        }
        else
        {
            tier1_sweep_evict(s, loc);
        }
    }
    tier1_sweep_retire(s, node);
    uint64_t arg_in_use = 0;
    for (uint32_t a = 0; a < uses; a += 1)
    {
        if (stacked[a] == 0 && deferred[a] == 0)
        {
            arg_in_use |= UINT64_C(1) << argument_registers[a];
        }
    }
    for (uint32_t a = 0; s->error == TIER1_EMIT_OK && a < arguments; a += 1)
    {
        if (deferred[a] != 0)
        {
            const uint32_t arg_value = plan->effective_use_values[first + a];
            const uint32_t wanted = kinds[a] == BUSTER_TIER1_PLACE_VECTOR ? 32u + indices[a] :
                                    indices[a] < BUSTER_ABI_INTEGER_ARGUMENTS ? tier1_select_parameter_registers[indices[a]] : BUSTER_TIER1_SWEEP_NONE;
            if (wanted < BUSTER_TIER1_SWEEP_LOCATIONS && (arg_in_use >> wanted & 1) == 0)
            {
                tier1_sweep_load(s, arg_value, wanted);
                argument_registers[a] = wanted;
                arg_in_use |= UINT64_C(1) << wanted;
                deferred[a] = 0;
            }
        }
    }
    for (uint32_t a = 0; s->error == TIER1_EMIT_OK && a < arguments; a += 1)
    {
        if (deferred[a] != 0)
        {
            const uint32_t arg_value = plan->effective_use_values[first + a];
            const uint32_t cls = kinds[a] == BUSTER_TIER1_PLACE_VECTOR ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL;
            const uint64_t free_call = s->allocatable & tier1_sweep_class_mask(cls) & ~s->callee & ~arg_in_use;
            if (free_call != 0)
            {
                const uint32_t loc = (uint32_t)__builtin_ctzll(free_call);
                tier1_sweep_load(s, arg_value, loc);
                argument_registers[a] = loc;
                arg_in_use |= UINT64_C(1) << loc;
            }
            else
            {
                const uint32_t loc = tier1_sweep_ensure(s, arg_value, arg_in_use, BUSTER_TIER1_SWEEP_NONE);
                tier1_sweep_release(s, loc);
                argument_registers[a] = loc;
                arg_in_use |= UINT64_C(1) << loc;
            }
        }
    }
    const bool value = (s->flags[node] & BUSTER_TIER1_SWEEP_VALUE) != 0;
    const bool floating = (s->flags[node] & BUSTER_TIER1_SWEEP_FLOAT) != 0;
    uint32_t destination = floating ? 32 : X86_REGISTER_RAX;
    if (value && !floating)
    {
        const uint64_t free = s->callee & s->allocatable & ~s->held;
        const uint32_t phi_target = s->has_phis && (s->off & BUSTER_TIER1_SWEEP_OFF_PHI_HINTS) == 0 ? s->phi_of[node] : BUSTER_TIER1_SWEEP_NONE;
        const uint32_t exact_phi = phi_target != BUSTER_TIER1_SWEEP_NONE ? s->phi_register[phi_target] : UINT8_MAX;
        const bool block_exit_phi = s->def_next[node] != BUSTER_TIER1_SWEEP_DEAD && s->def_next[node] >= function->block_offsets[s->block + 1] &&
                                    exact_phi < 16 && (s->allocatable & ~s->held & (UINT64_C(1) << exact_phi)) != 0;
        if (tier1_sweep_keeps(s, node, 0))
        {
            const uint32_t web = phi_target != BUSTER_TIER1_SWEEP_NONE ? s->phi_web[node] : BUSTER_TIER1_SWEEP_NONE;
            const uint32_t wreg = web != BUSTER_TIER1_SWEEP_NONE ? s->web_reg[web] : UINT8_MAX;
            destination = exact_phi < 16 && (free >> exact_phi & 1) != 0 ? exact_phi : wreg < 16 && (free >> wreg & 1) != 0 ? wreg : free != 0 ? (uint32_t)__builtin_ctzll(free) : destination;
        }
        else if (block_exit_phi)
        {
            destination = exact_phi;
        }
    }
    if (s->error == TIER1_EMIT_OK)
    {
        const Tier1EmitError called = tier1_emit_call(plan, node, argument_registers, 0, 0, destination, NULL, &s->buffer, s->scratch, s->emitted);
        if (called != TIER1_EMIT_OK)
        {
            BUSTER_TIER1_SWEEP_FAIL(s, called, node);
        }
    }
    s->call_count += 1;
    if (value && s->error == TIER1_EMIT_OK)
    {
        s->registers[node] = (uint8_t)destination;
        tier1_sweep_defined(s, node, destination);
    }
}

static void tier1_sweep_move_add(Tier1SweepMoves* moves, uint32_t class, uint32_t source, uint32_t destination)
{
    if (moves->count[class] < BUSTER_TIER1_SWEEP_MOVES)
    {
        moves->sources[class][moves->count[class]] = source;
        moves->destinations[class][moves->count[class]] = destination;
        moves->count[class] += 1;
    }
    else
    {
        moves->overflowed = true;
    }
}

// Where an edge's reader finds `value` as the block ends: its register, else its recomputation (`recomputed`), else
// its slot.
static void tier1_sweep_move_from(Tier1Sweep* s, Tier1SweepMoves* moves, uint32_t value, uint32_t destination)
{
    const uint32_t class = (s->flags[value] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL;
    const uint32_t location = s->registers[value];
    if (destination >= BUSTER_TIER1_SWEEP_SLOT && (s->flags[value] & BUSTER_TIER1_SWEEP_SPILLED) != 0 &&
        BUSTER_TIER1_SWEEP_SLOT + s->home[value] == destination && tier1_sweep_saved(s, value))
    {
        // Already stored in its exact destination slot along this path.
    }
    else if (location != UINT8_MAX)
    {
        if (location != destination)
        {
            tier1_sweep_move_add(moves, class, location, destination);
        }
    }
    else if ((s->flags[value] & BUSTER_TIER1_SWEEP_RECOMPUTED) != 0)
    {
        if (moves->recomputed < BUSTER_TIER1_SWEEP_MOVES)
        {
            moves->recomputed_values[moves->recomputed] = value;
            moves->recomputed_destinations[moves->recomputed] = destination;
            moves->recomputed += 1;
        }
        else
        {
            moves->overflowed = true;
        }
    }
    else if ((s->flags[value] & BUSTER_TIER1_SWEEP_SPILLED) != 0)
    {
        if (BUSTER_TIER1_SWEEP_SLOT + s->home[value] != destination)
        {
            tier1_sweep_move_add(moves, class, BUSTER_TIER1_SWEEP_SLOT + s->home[value], destination);
        }
    }
    else
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, value);
    }
}

typedef struct Tier1SweepLoopCandidate Tier1SweepLoopCandidate;
struct Tier1SweepLoopCandidate
{
    uint32_t value;
    double reads;
    double call_clobbers;
    double read_turns;
    double call_turns;
    float weight;
    uint32_t last_read_block;
    uint32_t last_call_block;
    uint8_t cls;
    uint8_t is_phi;
    uint8_t crosses;
    uint8_t cur_reg;
    uint8_t assigned;
};

static bool tier1_sweep_entry_contains(const uint32_t* entry, uint64_t entered, uint32_t value)
{
    bool found = false;
    for (uint64_t left = entered; !found && left != 0; left &= left - 1)
    {
        found = entry[(uint32_t)__builtin_ctzll(left)] == value;
    }
    return found;
}

static uint32_t tier1_sweep_phi_preferred_reg(const Tier1Sweep* s, uint32_t successor, uint32_t phi, bool use_hint, uint64_t free_mask)
{
    uint32_t pref = UINT8_MAX;
    const uint32_t web = s->has_phis && (s->off & BUSTER_TIER1_SWEEP_OFF_PHI_HINTS) == 0 ? s->phi_web[phi] : BUSTER_TIER1_SWEEP_NONE;
    const uint32_t wreg = web != BUSTER_TIER1_SWEEP_NONE ? s->web_reg[web] : UINT8_MAX;
    const uint32_t operand = tier1_sweep_phi_operand(s->plan, phi, s->block);
    const uint32_t op_reg = operand < s->count && !tier1_sweep_live_in(s, successor, operand) ? s->registers[operand] : UINT8_MAX;
    const uint32_t phint = use_hint && s->hint_at[phi] == s->def_next[phi] && s->def_next[phi] != BUSTER_TIER1_SWEEP_DEAD ? s->hint[phi] : UINT8_MAX;
    const uint32_t whint = use_hint && web != BUSTER_TIER1_SWEEP_NONE ? s->web_hint[web] : UINT8_MAX;
    if (wreg < BUSTER_TIER1_SWEEP_LOCATIONS && (free_mask >> wreg & 1) != 0)
    {
        pref = wreg;
    }
    else if (op_reg < BUSTER_TIER1_SWEEP_LOCATIONS && (free_mask >> op_reg & 1) != 0)
    {
        pref = op_reg;
    }
    else if (phint < BUSTER_TIER1_SWEEP_LOCATIONS && (free_mask >> phint & 1) != 0)
    {
        pref = phint;
    }
    else if (whint < BUSTER_TIER1_SWEEP_LOCATIONS && (free_mask >> whint & 1) != 0)
    {
        pref = whint;
    }
    return pref;
}

static bool tier1_sweep_cand_before(const Tier1SweepLoopCandidate* cands, uint64_t callee_avail, uint32_t a, uint32_t b, uint32_t mode)
{
    const Tier1SweepLoopCandidate* ca = &cands[a];
    const Tier1SweepLoopCandidate* cb = &cands[b];
    int cmp = 0;
    if (mode == 0u)
    {
        const double gain_a = ca->reads < 2.0 * ca->call_clobbers ? ca->reads : 2.0 * ca->call_clobbers;
        const double gain_b = cb->reads < 2.0 * cb->call_clobbers ? cb->reads : 2.0 * cb->call_clobbers;
        if (gain_a != gain_b)
        {
            cmp = gain_a > gain_b ? -1 : 1;
        }
    }
    if (cmp == 0 && ca->reads != cb->reads)
    {
        cmp = ca->reads > cb->reads ? -1 : 1;
    }
    if (cmp == 0 && mode == 0u)
    {
        const uint32_t ac = ca->cur_reg < 16 && (callee_avail >> ca->cur_reg & 1) != 0 ? 1u : 0u;
        const uint32_t bc = cb->cur_reg < 16 && (callee_avail >> cb->cur_reg & 1) != 0 ? 1u : 0u;
        if (ac != bc)
        {
            cmp = ac > bc ? -1 : 1;
        }
    }
    if (cmp == 0 && mode == 1u)
    {
        const uint32_t ar = ca->cur_reg < BUSTER_TIER1_SWEEP_LOCATIONS ? 1u : 0u;
        const uint32_t br = cb->cur_reg < BUSTER_TIER1_SWEEP_LOCATIONS ? 1u : 0u;
        if (ar != br)
        {
            cmp = ar > br ? -1 : 1;
        }
    }
    if (cmp == 0 && ca->weight != cb->weight)
    {
        cmp = ca->weight > cb->weight ? -1 : 1;
    }
    if (cmp == 0)
    {
        cmp = a < b ? -1 : 1;
    }
    return cmp < 0;
}

static void tier1_sweep_sort_cands(const Tier1SweepLoopCandidate* cands, uint64_t callee_avail, uint32_t* order, uint32_t count, uint32_t mode)
{
    uint32_t gap = 1;
    while (gap < count / 3u)
    {
        gap = gap * 3u + 1u;
    }
    for (; gap > 0; gap /= 3u)
    {
        for (uint32_t i = gap; i < count; i += 1)
        {
            const uint32_t key = order[i];
            uint32_t j = i;
            while (j >= gap && tier1_sweep_cand_before(cands, callee_avail, key, order[j - gap], mode))
            {
                order[j] = order[j - gap];
                j -= gap;
            }
            order[j] = key;
        }
    }
}

// Demand-driven entry state for loop header `successor`: promotes profitable cross-call readers to callee-saved
// registers (Phase A), preserves remaining preheader cur_reg holders in place unless call-clobbered or unread under
// pressure (Phase B), and places remaining phis and hot reads (Phase C).
static void tier1_sweep_enter_loop(Tier1Sweep* s, uint32_t successor)
{
    const IrFunction* function = s->function;
    uint32_t* entry = s->entry + (uint64_t)successor * BUSTER_TIER1_SWEEP_LOCATIONS;
    uint64_t entered = 0;
    memset(entry, 0xff, BUSTER_TIER1_SWEEP_LOCATIONS * sizeof(uint32_t));
    uint64_t* stored_in = &s->stored_in[(uint64_t)successor * s->words];
    const uint64_t* live_in = &s->live_in[(uint64_t)successor * s->words];
    for (uint32_t w = 0; w < s->words; w += 1)
    {
        stored_in[w] = s->stored[w] & live_in[w];
    }
    uint32_t live_cnt = 0;
    for (uint32_t w = 0; w < s->words; w += 1)
    {
        live_cnt += (uint32_t)__builtin_popcountll(live_in[w]);
    }
    uint32_t phi_cnt = 0;
    for (uint32_t phi = function->block_offsets[successor]; phi < function->block_offsets[successor + 1] && function->op[phi] == IR_PHI; phi += 1)
    {
        phi_cnt += s->plan->covered[phi] == 0 && (s->flags[phi] & BUSTER_TIER1_SWEEP_VALUE) != 0 && (s->flags[phi] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0 ? 1u : 0u;
    }
    const uint32_t max_cands = live_cnt + phi_cnt + 1u;
    const uint64_t mark = s->scratch->length;
    bool ok = true;
    Tier1SweepLoopCandidate* cands = ir_allocate(s->scratch, max_cands, sizeof(Tier1SweepLoopCandidate), &ok);
    uint32_t* idx_buf = ir_allocate_written(s->scratch, max_cands, 4, &ok);
    uint32_t* win_buf = ir_allocate_written(s->scratch, BUSTER_TIER1_SWEEP_LOCATIONS + 1u, 4, &ok);
    uint64_t* cand_live_mask = ir_allocate(s->scratch, (uint64_t)s->words + 1, 8, &ok);
    uint32_t cand_count = 0;
    if (ok)
    {
        s->loop_stamp += 1u;
        const uint32_t stamp = s->loop_stamp;
        for (uint32_t w = 0; w < s->words; w += 1)
        {
            for (uint64_t left = live_in[w]; left != 0; left &= left - 1)
            {
                const uint32_t v = s->global_values[w * 64 + (uint32_t)__builtin_ctzll(left)];
                if ((s->registers[v] != UINT8_MAX || (s->flags[v] & BUSTER_TIER1_SWEEP_SPILLED) != 0) &&
                    (s->flags[v] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0)
                {
                    const uint32_t id = s->global_ids[v];
                    if (id != BUSTER_TIER1_SWEEP_NONE)
                    {
                        cand_live_mask[id / 64] |= UINT64_C(1) << (id % 64);
                    }
                    s->loop_cand_stamp[v] = stamp;
                    s->loop_cand_idx[v] = cand_count;
                    cands[cand_count] = (Tier1SweepLoopCandidate){
                        .value = v,
                        .weight = s->weight[v],
                        .cls = (s->flags[v] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL,
                        .cur_reg = s->registers[v],
                        .assigned = UINT8_MAX,
                    };
                    cand_count += 1u;
                }
            }
        }
        const uint32_t start_place = s->place[successor];
        const uint32_t end_place = s->loop_end[successor];
        const uint32_t phi_start = cand_count;
        uint32_t first_non_phi = function->block_offsets[successor];
        for (uint32_t phi = first_non_phi; phi < function->block_offsets[successor + 1] && function->op[phi] == IR_PHI; phi += 1)
        {
            first_non_phi = phi + 1u;
            if (s->plan->covered[phi] == 0 && (s->flags[phi] & BUSTER_TIER1_SWEEP_VALUE) != 0 && (s->flags[phi] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0)
            {
                const uint16_t lr = s->def_local_reads[phi];
                const uint32_t id = s->global_ids[phi];
                if (id != BUSTER_TIER1_SWEEP_NONE)
                {
                    cand_live_mask[id / 64] |= UINT64_C(1) << (id % 64);
                }
                const uint32_t ci = cand_count;
                s->loop_cand_stamp[phi] = stamp;
                s->loop_cand_idx[phi] = ci;
                cands[ci] = (Tier1SweepLoopCandidate){
                    .value = phi,
                    .reads = (double)lr * s->frequency[successor],
                    .call_clobbers = s->def_local_crosses[phi] != 0 ? s->frequency[successor] : 0.0,
                    .read_turns = lr != 0 ? s->base_flow[successor] : 0.0,
                    .call_turns = s->def_local_crosses[phi] != 0 ? s->base_flow[successor] : 0.0,
                    .weight = s->weight[phi],
                    .last_read_block = lr != 0 ? successor + 1u : 0u,
                    .last_call_block = s->def_local_crosses[phi] != 0 ? successor + 1u : 0u,
                    .cls = (s->flags[phi] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL,
                    .is_phi = 1u,
                    .crosses = s->def_local_crosses[phi],
                    .cur_reg = UINT8_MAX,
                    .assigned = UINT8_MAX,
                };
                cand_count += 1u;
            }
        }
        if (s->has_phis && cand_count > phi_start)
        {
            for (uint32_t node = first_non_phi; node < function->block_offsets[successor + 1]; node += 1)
            {
                if (s->plan->covered[node] == 0 && (s->flags[node] & BUSTER_TIER1_SWEEP_VALUE) != 0 &&
                    (s->flags[node] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0 && s->loop_cand_stamp[node] != stamp)
                {
                    const uint32_t w = s->phi_web[node];
                    if (w != BUSTER_TIER1_SWEEP_NONE)
                    {
                        uint32_t matched_ci = BUSTER_TIER1_SWEEP_NONE;
                        for (uint32_t ci = phi_start; matched_ci == BUSTER_TIER1_SWEEP_NONE && ci < cand_count; ci += 1)
                        {
                            if (s->phi_web[cands[ci].value] == w &&
                                ((s->flags[node] ^ s->flags[cands[ci].value]) & BUSTER_TIER1_SWEEP_FLOAT) == 0)
                            {
                                matched_ci = ci;
                            }
                        }
                        if (matched_ci != BUSTER_TIER1_SWEEP_NONE)
                        {
                            s->loop_cand_stamp[node] = stamp;
                            s->loop_cand_idx[node] = matched_ci;
                            const uint32_t nid = s->global_ids[node];
                            if (nid != BUSTER_TIER1_SWEEP_NONE)
                            {
                                cand_live_mask[nid / 64] |= UINT64_C(1) << (nid % 64);
                            }
                            if (s->def_local_crosses[node] != 0 && cands[matched_ci].last_call_block != successor + 1u)
                            {
                                cands[matched_ci].crosses = 1u;
                                cands[matched_ci].last_call_block = successor + 1u;
                                cands[matched_ci].call_clobbers += s->frequency[successor];
                                cands[matched_ci].call_turns += s->base_flow[successor];
                            }
                        }
                    }
                }
            }
        }
        if (s->has_phis && cand_count > phi_start)
        {
            for (uint32_t ci = phi_start; ci < cand_count; ci += 1)
            {
                const uint32_t v = cands[ci].value;
                const uint32_t p = s->phi_of[v];
                if (s->static_reads[v] == 1u && p < s->count && p != v && function->op[p] == IR_PHI && s->plan->covered[p] == 0 &&
                    (s->flags[p] & BUSTER_TIER1_SWEEP_VALUE) != 0 && (s->flags[p] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0 &&
                    ((s->flags[p] ^ s->flags[v]) & BUSTER_TIER1_SWEEP_FLOAT) == 0 && s->loop_cand_stamp[p] != stamp)
                {
                    const uint32_t pb = s->cfg->instruction_blocks[p];
                    if (s->place[pb] > start_place && s->place[pb] < end_place)
                    {
                        s->loop_cand_stamp[p] = stamp;
                        s->loop_cand_idx[p] = ci;
                        const uint32_t pid = s->global_ids[p];
                        if (pid != BUSTER_TIER1_SWEEP_NONE)
                        {
                            cand_live_mask[pid / 64] |= UINT64_C(1) << (pid % 64);
                        }
                    }
                }
            }
        }
        uint32_t loop_peak[2] = { 0u, 0u };
        for (uint32_t k = start_place; k < end_place; k += 1)
        {
            const uint32_t b = s->order[k];
            if (s->block_peak[2 * b] > loop_peak[0])
            {
                loop_peak[0] = s->block_peak[2 * b];
            }
            if (s->block_peak[2 * b + 1] > loop_peak[1])
            {
                loop_peak[1] = s->block_peak[2 * b + 1];
            }
            if (k > start_place && s->has_phis && cand_count > phi_start)
            {
                for (uint32_t p = function->block_offsets[b]; p < function->block_offsets[b + 1] && function->op[p] == IR_PHI; p += 1)
                {
                    if (s->loop_cand_stamp[p] == stamp)
                    {
                        Tier1SweepLoopCandidate* c = &cands[s->loop_cand_idx[p]];
                        const uint16_t lr = s->def_local_reads[p];
                        if (lr != 0u)
                        {
                            c->reads += (double)lr * s->frequency[b];
                            if (c->last_read_block != b + 1u)
                            {
                                c->last_read_block = b + 1u;
                                c->read_turns += s->base_flow[b];
                            }
                        }
                        if (s->def_local_crosses[p] != 0)
                        {
                            c->crosses = 1u;
                            if (c->last_call_block != b + 1u)
                            {
                                c->last_call_block = b + 1u;
                                c->call_clobbers += s->frequency[b];
                                c->call_turns += s->base_flow[b];
                            }
                        }
                    }
                }
            }
            for (uint32_t t = s->first_offsets[2 * b]; t < s->first_offsets[2 * b + 1]; t += 1)
            {
                const uint32_t v = s->first_values[t];
                if (s->loop_cand_stamp[v] == stamp)
                {
                    Tier1SweepLoopCandidate* c = &cands[s->loop_cand_idx[v]];
                    c->reads += (double)s->first_counts[t] * s->frequency[b];
                    if (c->last_read_block != b + 1u)
                    {
                        c->last_read_block = b + 1u;
                        c->read_turns += s->base_flow[b];
                    }
                    if (s->first_crosses[t] != 0)
                    {
                        c->crosses = 1u;
                        if (c->last_call_block != b + 1u)
                        {
                            c->last_call_block = b + 1u;
                            c->call_clobbers += s->frequency[b];
                            c->call_turns += s->base_flow[b];
                        }
                    }
                }
            }
            if (s->block_calls[b] != 0)
            {
                const uint64_t* b_live = &s->live_in[(uint64_t)b * s->words];
                for (uint32_t w = 0; w < s->words; w += 1)
                {
                    for (uint64_t left = b_live[w] & cand_live_mask[w]; left != 0; left &= left - 1)
                    {
                        const uint32_t v = s->global_values[w * 64 + (uint32_t)__builtin_ctzll(left)];
                        if (s->loop_cand_stamp[v] == stamp)
                        {
                            Tier1SweepLoopCandidate* c = &cands[s->loop_cand_idx[v]];
                            if (c->last_read_block != b + 1u && c->last_call_block != b + 1u)
                            {
                                c->crosses = 1u;
                                c->last_call_block = b + 1u;
                                c->call_clobbers += s->frequency[b];
                                c->call_turns += s->base_flow[b];
                            }
                        }
                    }
                }
            }
        }
        const double h_freq = s->frequency[successor];
        const double h_flow = s->base_flow[successor];
        const uint32_t h_preds = s->cfg->predecessor_offsets[successor + 1] - s->cfg->predecessor_offsets[successor];
        uint32_t used_callee_local = s->used_callee;
        for (uint32_t cls = 0; cls < 2u; cls += 1)
        {
            const uint64_t avail_mask = s->allocatable & tier1_sweep_class_mask(cls);
            const uint32_t avail_count = (uint32_t)__builtin_popcountll(avail_mask);
            const uint64_t callee_avail = cls == BUSTER_TIER1_SWEEP_GENERAL ? (s->callee & avail_mask) : 0u;
            const uint32_t num_callee = (uint32_t)__builtin_popcountll(callee_avail);
            // Phase A: callee-saved registers for hot cross-call loop values.
            if (cls == BUSTER_TIER1_SWEEP_GENERAL && num_callee != 0)
            {
                uint64_t pre_held_callee = 0;
                uint32_t pre_callee_cand[16];
                for (uint32_t r = 0; r < 16u; r += 1)
                {
                    pre_callee_cand[r] = BUSTER_TIER1_SWEEP_NONE;
                }
                for (uint32_t j = 0; j < cand_count; j += 1)
                {
                    if (!cands[j].is_phi && cands[j].cls == BUSTER_TIER1_SWEEP_GENERAL && cands[j].cur_reg < 16 && (callee_avail >> cands[j].cur_reg & 1) != 0)
                    {
                        pre_held_callee |= UINT64_C(1) << cands[j].cur_reg;
                        pre_callee_cand[cands[j].cur_reg] = j;
                    }
                }
                uint32_t a_count = 0;
                for (uint32_t j = 0; j < cand_count; j += 1)
                {
                    if (cands[j].cls == cls && cands[j].reads > 0.0 && cands[j].call_clobbers > 0.0)
                    {
                        idx_buf[a_count++] = j;
                    }
                }
                tier1_sweep_sort_cands(cands, callee_avail, idx_buf, a_count, 0u);
                uint32_t wcount = 0;
                uint64_t paid_left = callee_avail & used_callee_local & ~entered;
                uint64_t total_left = callee_avail & ~entered;
                const uint32_t used_c = (uint32_t)__builtin_popcount(used_callee_local);
                uint32_t budget_left = used_c < s->callee_budget ? s->callee_budget - used_c : 0u;
                for (uint32_t i = 0; i < a_count && total_left != 0; i += 1)
                {
                    const Tier1SweepLoopCandidate* c = &cands[idx_buf[i]];
                    const bool has_paid = paid_left != 0;
                    const bool phase_b_drop = c->call_turns > 0.0 &&
                                              (c->read_turns < 2.0 * c->call_turns || c->read_turns < 0.5 * h_flow ||
                                               (!c->is_phi && tier1_sweep_saved(s, c->value) && c->read_turns < h_flow));
                    const double gain = phase_b_drop ? c->reads : (c->reads < 2.0 * c->call_clobbers ? c->reads : 2.0 * c->call_clobbers);
                    const bool prof = has_paid || budget_left != 0 || gain > BUSTER_TIER1_SWEEP_SAVE_WEIGHT ||
                                      (s->static_calls[c->value] >= 2u && s->static_reads[c->value] >= 3u) ||
                                      (s->off & BUSTER_TIER1_SWEEP_OFF_WEIGHTS) != 0;
                    if (prof)
                    {
                        win_buf[wcount++] = idx_buf[i];
                        if (has_paid)
                        {
                            paid_left &= paid_left - 1;
                        }
                        else if (budget_left != 0)
                        {
                            budget_left -= 1u;
                        }
                        total_left &= total_left - 1;
                    }
                }
                for (uint32_t i = 0; i < wcount; i += 1)
                {
                    Tier1SweepLoopCandidate* c = &cands[win_buf[i]];
                    const uint32_t pref = c->is_phi ? tier1_sweep_phi_preferred_reg(s, successor, c->value, false, callee_avail & ~entered) : c->cur_reg;
                    if (pref < 16 && ((callee_avail & ~entered) >> pref & 1) != 0)
                    {
                        c->assigned = (uint8_t)pref;
                        entered |= UINT64_C(1) << pref;
                        used_callee_local |= (uint32_t)(s->callee >> pref & 1) << pref;
                        if (!c->is_phi && c->cur_reg == pref)
                        {
                            pre_held_callee &= ~(UINT64_C(1) << pref);
                        }
                    }
                }
                for (uint32_t i = 0; i < wcount; i += 1)
                {
                    Tier1SweepLoopCandidate* c = &cands[win_buf[i]];
                    if (c->assigned == UINT8_MAX)
                    {
                        const uint64_t free_c = callee_avail & ~entered;
                        const uint64_t unheld = free_c & ~pre_held_callee;
                        uint32_t loc = BUSTER_TIER1_SWEEP_NONE;
                        if (unheld != 0)
                        {
                            const uint64_t paid_u = unheld & used_callee_local;
                            loc = (uint32_t)__builtin_ctzll(paid_u != 0 ? paid_u : unheld);
                        }
                        else if (free_c != 0)
                        {
                            const double gain = c->reads < 2.0 * c->call_clobbers ? c->reads : 2.0 * c->call_clobbers;
                            const bool inner = s->loop_depth[s->block] > 0u;
                            uint32_t best_r = BUSTER_TIER1_SWEEP_NONE;
                            float best_w = 0.0f;
                            for (uint64_t left = free_c; left != 0; left &= left - 1)
                            {
                                const uint32_t r = (uint32_t)__builtin_ctzll(left);
                                const uint32_t idx = pre_callee_cand[r];
                                if (idx != BUSTER_TIER1_SWEEP_NONE)
                                {
                                    const Tier1SweepLoopCandidate* h = &cands[idx];
                                    const bool profitable = h->reads == 0.0 && (inner ? (c->call_clobbers >= 0.5 * h_freq && c->weight > h->weight) : (gain > 2.0 * s->frequency[s->block]));
                                    if (profitable && (best_r == BUSTER_TIER1_SWEEP_NONE || h->weight < best_w))
                                    {
                                        best_r = r;
                                        best_w = h->weight;
                                    }
                                }
                            }
                            loc = best_r;
                        }
                        if (loc != BUSTER_TIER1_SWEEP_NONE)
                        {
                            c->assigned = (uint8_t)loc;
                            entered |= UINT64_C(1) << loc;
                            used_callee_local |= (uint32_t)(s->callee >> loc & 1) << loc;
                            pre_held_callee &= ~(UINT64_C(1) << loc);
                        }
                    }
                }
            }
            // Phase B: preserve remaining preheader cur_reg holders in place unless evicted by call clobbers or unread under pressure.
            for (uint32_t j = 0; j < cand_count; j += 1)
            {
                Tier1SweepLoopCandidate* c = &cands[j];
                if (c->cls == cls && c->assigned == UINT8_MAX && !c->is_phi && c->cur_reg < BUSTER_TIER1_SWEEP_LOCATIONS &&
                    ((avail_mask & ~entered) >> c->cur_reg & 1) != 0)
                {
                    const bool clobbered = cls == BUSTER_TIER1_SWEEP_VECTOR || (s->callee >> c->cur_reg & 1) == 0;
                    const bool saved = tier1_sweep_saved(s, c->value);
                    const bool drop_call = clobbered && ((c->call_turns > 0.0 && (c->read_turns < 2.0 * c->call_turns || c->read_turns < 0.5 * h_flow || (saved && c->read_turns < h_flow))) || (h_preds > 4u && c->read_turns < 0.5 * h_flow));
                    const bool drop_unread = clobbered && c->reads == 0.0 && (saved || c->call_clobbers > 0.0 || loop_peak[cls] >= avail_count || h_preds > 2u);
                    if (!drop_call && !drop_unread)
                    {
                        c->assigned = c->cur_reg;
                        entered |= UINT64_C(1) << c->cur_reg;
                        used_callee_local |= c->cur_reg < 16 ? (uint32_t)(s->callee >> c->cur_reg & 1) << c->cur_reg : 0u;
                    }
                }
            }
            // Phase C: place remaining phis and promote unassigned hot reads with working register headroom.
            uint32_t c_count = 0;
            for (uint32_t j = 0; j < cand_count; j += 1)
            {
                const Tier1SweepLoopCandidate* c = &cands[j];
                if (c->cls == cls && c->assigned == UINT8_MAX &&
                    (c->is_phi || (c->reads >= h_freq && (c->call_clobbers == 0.0 || c->reads >= 2.0 * c->call_clobbers))))
                {
                    idx_buf[c_count++] = j;
                }
            }
            tier1_sweep_sort_cands(cands, callee_avail, idx_buf, c_count, 1u);
            for (uint32_t i = 0; i < c_count; i += 1)
            {
                Tier1SweepLoopCandidate* c = &cands[idx_buf[i]];
                const uint64_t free = avail_mask & ~entered;
                if (free != 0 && (c->is_phi || (uint32_t)__builtin_popcountll(free) > 2u))
                {
                    const uint64_t pref_mask = cls == BUSTER_TIER1_SWEEP_GENERAL && c->crosses && (free & s->callee & used_callee_local) != 0 ? (free & s->callee) : free;
                    const uint32_t pref = c->is_phi ? tier1_sweep_phi_preferred_reg(s, successor, c->value, true, pref_mask) : c->cur_reg;
                    const uint64_t cand_avoid = cls == BUSTER_TIER1_SWEEP_GENERAL
                                                ? (((s->avoid_fixed[c->value] & 1u) != 0 ? (UINT64_C(1) << X86_REGISTER_RCX) : 0u) |
                                                   ((s->avoid_fixed[c->value] & 2u) != 0 ? ((UINT64_C(1) << X86_REGISTER_RAX) | (UINT64_C(1) << X86_REGISTER_RDX)) : 0u))
                                                : 0u;
                    const bool pref_ok = pref < BUSTER_TIER1_SWEEP_LOCATIONS && (free >> pref & 1) != 0 &&
                                         (cls == BUSTER_TIER1_SWEEP_VECTOR ||
                                          ((!c->crosses || (s->callee >> pref & 1) != 0 || (free & s->callee & used_callee_local) == 0) &&
                                           ((cand_avoid >> pref & 1) == 0 || (free & ~s->callee & ~cand_avoid) == 0)));
                    uint32_t loc = BUSTER_TIER1_SWEEP_NONE;
                    if (pref_ok)
                    {
                        loc = pref;
                    }
                    else if (cls == BUSTER_TIER1_SWEEP_GENERAL)
                    {
                        const uint64_t free_caller = free & ~s->callee;
                        const uint64_t free_paid = free & s->callee & used_callee_local;
                        if (!c->crosses && free_caller != 0)
                        {
                            const uint64_t fc_quiet = free_caller & ~s->resident_mask & ~cand_avoid;
                            const uint64_t fc_res = free_caller & ~s->resident_mask;
                            const uint64_t fc_pick = fc_quiet != 0 ? fc_quiet : fc_res != 0 ? fc_res : free_caller;
                            loc = 63u - (uint32_t)__builtin_clzll(fc_pick);
                        }
                        else if (c->crosses && free_paid != 0)
                        {
                            loc = (uint32_t)__builtin_ctzll(free_paid);
                        }
                        else if (free_caller != 0)
                        {
                            const uint64_t fc_quiet = free_caller & ~s->resident_mask & ~cand_avoid;
                            const uint64_t fc_res = free_caller & ~s->resident_mask;
                            const uint64_t fc_pick = fc_quiet != 0 ? fc_quiet : fc_res != 0 ? fc_res : free_caller;
                            loc = 63u - (uint32_t)__builtin_clzll(fc_pick);
                        }
                        else if (free_paid != 0)
                        {
                            loc = (uint32_t)__builtin_ctzll(free_paid);
                        }
                        else if (c->reads >= h_freq || c->weight > BUSTER_TIER1_SWEEP_SAVE_WEIGHT || (s->off & BUSTER_TIER1_SWEEP_OFF_WEIGHTS) != 0)
                        {
                            loc = (uint32_t)__builtin_ctzll(free);
                        }
                    }
                    else
                    {
                        loc = (uint32_t)__builtin_ctzll(free);
                    }
                    const bool loc_clobbered = loc == BUSTER_TIER1_SWEEP_NONE || cls == BUSTER_TIER1_SWEEP_VECTOR || (s->callee >> loc & 1) == 0;
                    const bool cold_phi = c->is_phi && loc_clobbered &&
                                          ((s->def_local_reads[c->value] == 0u && c->call_turns >= 0.1 * h_flow) ||
                                           (s->def_local_reads[c->value] == 0u && h_preds > 4u && (c->call_turns > 0.0 || c->read_turns < 0.5 * h_flow || loop_peak[cls] >= avail_count)) ||
                                           (c->read_turns < 0.5 * h_flow && (c->call_turns > 0.0 || h_preds > 4u)));
                    const bool call_bad = loc_clobbered && ((c->call_turns > 0.0 && (c->read_turns < 2.0 * c->call_turns || !c->is_phi)) || cold_phi);
                    if (loc != BUSTER_TIER1_SWEEP_NONE && !call_bad)
                    {
                        c->assigned = (uint8_t)loc;
                        entered |= UINT64_C(1) << loc;
                        used_callee_local |= loc < 16 ? (uint32_t)(s->callee >> loc & 1) << loc : 0u;
                    }
                }
                else if (c->is_phi && free == 0)
                {
                    uint32_t victim_idx = BUSTER_TIER1_SWEEP_NONE;
                    for (uint32_t j = 0; j < cand_count; j += 1)
                    {
                        const Tier1SweepLoopCandidate* v = &cands[j];
                        if (v->cls == cls && !v->is_phi && v->assigned < BUSTER_TIER1_SWEEP_LOCATIONS && (v->reads == 0.0 || v->reads < c->reads))
                        {
                            const bool v_clobbered = cls == BUSTER_TIER1_SWEEP_VECTOR || (s->callee >> v->assigned & 1) == 0;
                            const bool phi_cold_bad = v_clobbered &&
                                                      ((s->def_local_reads[c->value] == 0u && c->call_turns >= 0.1 * h_flow) ||
                                                       (s->def_local_reads[c->value] == 0u && h_preds > 4u && (c->call_turns > 0.0 || c->read_turns < 0.5 * h_flow || loop_peak[cls] >= avail_count)) ||
                                                       (c->read_turns < 0.5 * h_flow && (c->call_turns > 0.0 || h_preds > 4u)));
                            const bool phi_call_bad = v_clobbered && ((c->call_turns > 0.0 && c->read_turns < 2.0 * c->call_turns) || phi_cold_bad);
                            const bool outer_callee_bad = !v_clobbered && s->loop_depth[s->block] > 0u && c->weight <= v->weight;
                            if (!phi_call_bad && !outer_callee_bad)
                            {
                                if (victim_idx == BUSTER_TIER1_SWEEP_NONE)
                                {
                                    victim_idx = j;
                                }
                                else
                                {
                                    const Tier1SweepLoopCandidate* cur_v = &cands[victim_idx];
                                    const bool v_zero = v->reads == 0.0;
                                    const bool cur_zero = cur_v->reads == 0.0;
                                    if ((v_zero && !cur_zero) ||
                                        (v_zero == cur_zero && (v->reads < cur_v->reads || (v->reads == cur_v->reads && tier1_sweep_saved(s, v->value) && !tier1_sweep_saved(s, cur_v->value)))))
                                    {
                                        victim_idx = j;
                                    }
                                }
                            }
                        }
                    }
                    if (victim_idx != BUSTER_TIER1_SWEEP_NONE)
                    {
                        const uint32_t loc = cands[victim_idx].assigned;
                        cands[victim_idx].assigned = UINT8_MAX;
                        c->assigned = (uint8_t)loc;
                    }
                }
            }
        }
        entered = 0;
        for (uint32_t j = 0; j < cand_count; j += 1)
        {
            const Tier1SweepLoopCandidate* c = &cands[j];
            const uint32_t v = c->value;
            if (c->assigned < BUSTER_TIER1_SWEEP_LOCATIONS)
            {
                const uint32_t loc = c->assigned;
                const uint32_t id = s->global_ids[v];
                entry[loc] = v;
                entered |= UINT64_C(1) << loc;
                s->used_callee |= loc < 16 ? (uint32_t)(s->callee >> loc & 1) << loc : 0u;
                if (id != BUSTER_TIER1_SWEEP_NONE && (s->always[id / 64] >> (id % 64) & 1) == 0)
                {
                    stored_in[id / 64] &= ~(UINT64_C(1) << (id % 64));
                }
                if (c->is_phi)
                {
                    s->phi_register[v] = (uint8_t)loc;
                    if (s->has_phis && (s->off & BUSTER_TIER1_SWEEP_OFF_PHI_HINTS) == 0 && s->phi_web[v] != BUSTER_TIER1_SWEEP_NONE)
                    {
                        s->web_reg[s->phi_web[v]] = (uint8_t)loc;
                    }
                }
            }
            else if (c->is_phi)
            {
                tier1_sweep_phi_memory(s, successor, v, BUSTER_IR_NONE);
            }
            else
            {
                const uint32_t def_block = s->cfg->instruction_blocks[v];
                const bool pre_hotter = !tier1_sweep_saved(s, v) && (s->off & BUSTER_TIER1_SWEEP_OFF_LAZY_STORES) == 0 && s->frequency[s->block] > s->frequency[def_block];
                if (pre_hotter)
                {
                    tier1_sweep_always(s, v, BUSTER_TIER1_SWEEP_AT_DEFINITION);
                }
                else
                {
                    const uint32_t id = s->global_ids[v];
                    tier1_sweep_home(s, v);
                    if (id != BUSTER_TIER1_SWEEP_NONE && (s->always[id / 64] >> (id % 64) & 1) == 0)
                    {
                        stored_in[id / 64] |= UINT64_C(1) << (id % 64);
                    }
                }
            }
        }
        // Phase D: keep hot loop-invariant SYMBOL_ADDRESS recomputables in {r8, r9, r10} when caller headroom allows.
        uint64_t caller_free = s->allocatable & ~s->callee & tier1_sweep_class_mask(BUSTER_TIER1_SWEEP_GENERAL) & ~entered;
        uint64_t res_free = caller_free & (uint64_t)BUSTER_TIER1_EMIT_CFG_RESIDENT;
        for (uint32_t w = 0; res_free != 0 && (uint32_t)__builtin_popcountll(caller_free) >= 3u && w < s->words; w += 1)
        {
            for (uint64_t left = live_in[w]; res_free != 0 && (uint32_t)__builtin_popcountll(caller_free) >= 3u && left != 0; left &= left - 1)
            {
                const uint32_t v = s->global_values[w * 64 + (uint32_t)__builtin_ctzll(left)];
                if (s->resident_reg[v] != UINT8_MAX && !tier1_sweep_entry_contains(entry, entered, v))
                {
                    uint32_t res_read_blocks = 0;
                    for (uint32_t k = start_place; res_read_blocks < 4u && k < end_place; k += 1)
                    {
                        const uint32_t b = s->order[k];
                        bool b_read = false;
                        for (uint32_t t = s->first_offsets[2 * b]; !b_read && t < s->first_offsets[2 * b + 1]; t += 1)
                        {
                            b_read = s->first_values[t] == v;
                        }
                        res_read_blocks += b_read ? 1u : 0u;
                    }
                    const bool already_here = s->resident_reg[v] < 16u && s->registers[v] == s->resident_reg[v] &&
                                              (res_free >> s->resident_reg[v] & 1) != 0 && s->loop_calls[successor] == 0;
                    if (res_read_blocks >= 4u || already_here)
                    {
                        const uint32_t loc = s->registers[v] < 16u && (res_free >> s->registers[v] & 1) != 0 ? s->registers[v] :
                                             s->resident_reg[v] < 16u && (res_free >> s->resident_reg[v] & 1) != 0 ? s->resident_reg[v] :
                                             (uint32_t)__builtin_ctzll(res_free);
                        entry[loc] = v;
                        entered |= UINT64_C(1) << loc;
                        s->resident_reg[v] = (uint8_t)loc;
                        s->resident_mask |= UINT64_C(1) << loc;
                        res_free &= ~(UINT64_C(1) << loc);
                        caller_free &= ~(UINT64_C(1) << loc);
                    }
                }
            }
        }
    }
    arena_pop_to(s->scratch, mark);
    s->entry_held[successor] = entered;
    s->entry_set[successor] = 1;
}

// A block's entry state from the state its first emitted predecessor ends with, or for a single-successor multi-pred
// latch block targeting an already-placed loop header by mirroring that header's entry layout.
static void tier1_sweep_enter(Tier1Sweep* s, uint32_t successor)
{
    if (s->loop_end[successor] != 0 && (s->off & BUSTER_TIER1_SWEEP_OFF_LOOP_RULE) == 0)
    {
        tier1_sweep_enter_loop(s, successor);
    }
    else
    {
        const IrFunction* function = s->function;
        uint32_t* entry = s->entry + (uint64_t)successor * BUSTER_TIER1_SWEEP_LOCATIONS;
        uint64_t entered = 0;
        memset(entry, 0xff, BUSTER_TIER1_SWEEP_LOCATIONS * sizeof(uint32_t));
        uint64_t* stored_in = &s->stored_in[(uint64_t)successor * s->words];
        const uint64_t* live_in = &s->live_in[(uint64_t)successor * s->words];
        for (uint32_t w = 0; w < s->words; w += 1)
        {
            stored_in[w] = s->stored[w] & live_in[w];
        }
        const uint32_t pred_count = s->cfg->predecessor_offsets[successor + 1] - s->cfg->predecessor_offsets[successor];
        const uint32_t s_first = s->cfg->successor_offsets[successor];
        const uint32_t succ_count = s->cfg->successor_offsets[successor + 1] - s_first;
        const uint32_t target = succ_count == 1 ? s->cfg->successors[s_first] : BUSTER_TIER1_SWEEP_NONE;
        const bool latch_match = s->loop_end[successor] == 0 && pred_count > 1 && succ_count == 1 && target < s->blocks &&
                                 s->loop_end[target] != 0 && s->entry_set[target] != 0 && (s->off & BUSTER_TIER1_SWEEP_OFF_LOOP_RULE) == 0;
        const uint32_t stamp = pred_count > 1 ? (s->loop_stamp += 1u) : 0u;
        if (pred_count > 1)
        {
            for (uint32_t k = s->first_offsets[2 * successor]; k < s->first_offsets[2 * successor + 1]; k += 1)
            {
                s->loop_cand_stamp[s->first_values[k]] = stamp;
            }
        }
        uint64_t mirrored = 0;
        if (latch_match)
        {
            const uint32_t* target_entry = s->entry + (uint64_t)target * BUSTER_TIER1_SWEEP_LOCATIONS;
            for (uint64_t left = s->entry_held[target]; left != 0; left &= left - 1)
            {
                const uint32_t loc = (uint32_t)__builtin_ctzll(left);
                const uint32_t t_val = target_entry[loc];
                uint32_t want = BUSTER_IR_NONE;
                if (t_val < s->count)
                {
                    if (function->op[t_val] == IR_PHI && s->cfg->instruction_blocks[t_val] == target)
                    {
                        const uint32_t src = tier1_sweep_phi_operand(s->plan, t_val, successor);
                        if (src < s->count)
                        {
                            const bool is_succ_phi = function->op[src] == IR_PHI && s->cfg->instruction_blocks[src] == successor;
                            if (is_succ_phi || tier1_sweep_live_in(s, successor, src))
                            {
                                want = src;
                            }
                            else if (s->cfg->instruction_blocks[src] == successor)
                            {
                                uint32_t t1 = BUSTER_IR_NONE;
                                uint32_t t2 = BUSTER_IR_NONE;
                                tier1_select_ties(s->plan, src, &t1, &t2);
                                if (t1 < s->count && ((s->flags[t1] ^ s->flags[src]) & BUSTER_TIER1_SWEEP_FLOAT) == 0 &&
                                    ((function->op[t1] == IR_PHI && s->cfg->instruction_blocks[t1] == successor) || tier1_sweep_live_in(s, successor, t1)))
                                {
                                    want = t1;
                                }
                                else if (t2 < s->count && ((s->flags[t2] ^ s->flags[src]) & BUSTER_TIER1_SWEEP_FLOAT) == 0 &&
                                         ((function->op[t2] == IR_PHI && s->cfg->instruction_blocks[t2] == successor) || tier1_sweep_live_in(s, successor, t2)))
                                {
                                    want = t2;
                                }
                            }
                        }
                    }
                    else if (tier1_sweep_live_in(s, successor, t_val))
                    {
                        want = t_val;
                    }
                }
                const bool want_float = want < s->count && (s->flags[want] & BUSTER_TIER1_SWEEP_FLOAT) != 0;
                const bool loc_float = loc >= 32;
                if (want < s->count && want_float == loc_float &&
                    (s->flags[want] & BUSTER_TIER1_SWEEP_VALUE) != 0 &&
                    ((s->flags[want] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0 || (s->resident_reg[want] != UINT8_MAX && s->registers[want] == loc)) &&
                    (s->allocatable >> loc & 1) != 0 && !tier1_sweep_entry_contains(entry, entered, want))
                {
                    entry[loc] = want;
                    entered |= UINT64_C(1) << loc;
                    s->used_callee |= loc < 16 ? (uint32_t)(s->callee >> loc & 1) << loc : 0;
                    if (function->op[want] == IR_PHI && s->cfg->instruction_blocks[want] == successor)
                    {
                        s->phi_register[want] = (uint8_t)loc;
                        if (s->has_phis && (s->off & BUSTER_TIER1_SWEEP_OFF_PHI_HINTS) == 0 && s->phi_web[want] != BUSTER_TIER1_SWEEP_NONE)
                        {
                            s->web_reg[s->phi_web[want]] = (uint8_t)loc;
                        }
                    }
                }
            }
            for (uint64_t left = s->entry_held[target] & ~entered; left != 0; left &= left - 1)
            {
                const uint32_t loc = (uint32_t)__builtin_ctzll(left);
                const uint32_t t_val = target_entry[loc];
                uint32_t want = BUSTER_IR_NONE;
                if (t_val < s->count && function->op[t_val] == IR_PHI && s->cfg->instruction_blocks[t_val] == target)
                {
                    const uint32_t src = tier1_sweep_phi_operand(s->plan, t_val, successor);
                    if (src < s->count && s->cfg->instruction_blocks[src] == successor &&
                        (function->op[src] == IR_ADD || function->op[src] == IR_SUB) &&
                        s->plan->effective_use_offsets[src] < s->plan->effective_use_offsets[src + 1])
                    {
                        const uint32_t u0 = s->plan->effective_use_values[s->plan->effective_use_offsets[src]];
                        if (u0 < s->count && ((s->flags[u0] ^ s->flags[src]) & BUSTER_TIER1_SWEEP_FLOAT) == 0 &&
                            ((function->op[u0] == IR_PHI && s->cfg->instruction_blocks[u0] == successor) || tier1_sweep_live_in(s, successor, u0)))
                        {
                            want = u0;
                        }
                    }
                }
                const bool want_float = want < s->count && (s->flags[want] & BUSTER_TIER1_SWEEP_FLOAT) != 0;
                const bool loc_float = loc >= 32;
                if (want < s->count && want_float == loc_float &&
                    (s->flags[want] & BUSTER_TIER1_SWEEP_VALUE) != 0 &&
                    (s->flags[want] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0 &&
                    (s->allocatable >> loc & 1) != 0 && !tier1_sweep_entry_contains(entry, entered, want))
                {
                    entry[loc] = want;
                    entered |= UINT64_C(1) << loc;
                    s->used_callee |= loc < 16 ? (uint32_t)(s->callee >> loc & 1) << loc : 0;
                    if (function->op[want] == IR_PHI && s->cfg->instruction_blocks[want] == successor)
                    {
                        s->phi_register[want] = (uint8_t)loc;
                        if (s->has_phis && (s->off & BUSTER_TIER1_SWEEP_OFF_PHI_HINTS) == 0 && s->phi_web[want] != BUSTER_TIER1_SWEEP_NONE)
                        {
                            s->web_reg[s->phi_web[want]] = (uint8_t)loc;
                        }
                    }
                }
            }
            mirrored = entered;
            for (uint64_t left = s->held; left != 0; left &= left - 1)
            {
                const uint32_t location = (uint32_t)__builtin_ctzll(left);
                const uint32_t holder = s->owner[location];
                if (holder < s->count && ((s->flags[holder] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0 || s->resident_reg[holder] != UINT8_MAX) &&
                    tier1_sweep_live_in(s, successor, holder) && !tier1_sweep_entry_contains(entry, entered, holder))
                {
                    const bool clobbered = location >= 16 || (s->callee >> location & 1) == 0;
                    const bool already_saved = tier1_sweep_saved(s, holder);
                    const uint32_t hid = s->global_ids[holder];
                    const bool always_saved = hid != BUSTER_TIER1_SWEEP_NONE && (s->always[hid / 64] >> (hid % 64) & 1) != 0;
                    if ((entered >> location & 1) == 0 && !(clobbered && already_saved && s->loop_cand_stamp[holder] != stamp && (s->resident_reg[holder] == UINT8_MAX || s->loop_depth[successor] == 0u)))
                    {
                        entry[location] = holder;
                        entered |= UINT64_C(1) << location;
                    }
                    else if (!always_saved && (s->flags[holder] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0)
                    {
                        tier1_sweep_home(s, holder);
                        if (hid != BUSTER_TIER1_SWEEP_NONE)
                        {
                            stored_in[hid / 64] |= UINT64_C(1) << (hid % 64);
                        }
                    }
                }
            }
        }
        else
        {
            const bool calling = s->loop_calls[successor] != 0 && (s->off & BUSTER_TIER1_SWEEP_OFF_LOOP_RULE) == 0;
            const double call_freq = s->frequency[successor];
            bool has_calling_pred = false;
            if (pred_count > 1)
            {
                for (uint32_t pe = s->cfg->predecessor_offsets[successor]; !has_calling_pred && pe < s->cfg->predecessor_offsets[successor + 1]; pe += 1)
                {
                    const uint32_t p = s->cfg->predecessors[pe];
                    has_calling_pred = p < s->blocks && s->block_calls[p] != 0u;
                }
            }
            for (uint64_t left = s->held; left != 0; left &= left - 1)
            {
                const uint32_t location = (uint32_t)__builtin_ctzll(left);
                const uint32_t holder = s->owner[location];
                if ((entered >> location & 1) == 0 && tier1_sweep_live_in(s, successor, holder))
                {
                    const uint32_t hid = s->global_ids[holder];
                    const bool always_saved = hid != BUSTER_TIER1_SWEEP_NONE && (s->always[hid / 64] >> (hid % 64) & 1) != 0;
                    const bool already_saved = tier1_sweep_saved(s, holder);
                    const bool clobbered = location >= 16 || (s->callee >> location & 1) == 0;
                    const bool drop_loop = calling && clobbered && (s->flags[holder] & BUSTER_TIER1_SWEEP_CROSSES) != 0 && (double)s->weight[holder] < call_freq;
                    const bool drop_join = pred_count > 1 && clobbered &&
                                           (s->resident_reg[holder] == UINT8_MAX || s->loop_depth[successor] == 0u) &&
                                           ((already_saved &&
                                             (s->loop_cand_stamp[holder] != stamp ?
                                              (s->loop_depth[successor] == 0u || (s->flags[holder] & BUSTER_TIER1_SWEEP_CROSSES) != 0 || pred_count > 2u || has_calling_pred) :
                                              (pred_count >= 3u && (s->loop_depth[successor] == 0u || (s->flags[holder] & BUSTER_TIER1_SWEEP_CROSSES) != 0)))) ||
                                            (!already_saved && (s->flags[holder] & BUSTER_TIER1_SWEEP_SPILLED) != 0 &&
                                             pred_count >= 3u &&
                                             (s->loop_depth[successor] == 0u || (s->flags[holder] & BUSTER_TIER1_SWEEP_CROSSES) != 0) &&
                                             s->loop_cand_stamp[holder] != stamp));
                    if (drop_loop || drop_join)
                    {
                        if (hid != BUSTER_TIER1_SWEEP_NONE && !always_saved && (s->flags[holder] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0)
                        {
                            tier1_sweep_home(s, holder);
                            stored_in[hid / 64] |= UINT64_C(1) << (hid % 64);
                        }
                    }
                    else
                    {
                        entry[location] = holder;
                        entered |= UINT64_C(1) << location;
                    }
                }
            }
            if (s->loop_depth[successor] > 0u && pred_count > 1u && s->block_calls[successor] == 0u && s->resident_mask != 0 &&
                s->block_calls[s->block] != 0u &&
                s->cfg->successor_offsets[s->block + 1] - s->cfg->successor_offsets[s->block] == 1u)
            {
                bool has_call_free_pred = false;
                for (uint32_t pe = s->cfg->predecessor_offsets[successor]; !has_call_free_pred && pe < s->cfg->predecessor_offsets[successor + 1]; pe += 1)
                {
                    const uint32_t p = s->cfg->predecessors[pe];
                    has_call_free_pred = p < s->blocks && s->block_calls[p] == 0u;
                }
                if (has_call_free_pred)
                {
                    for (uint32_t w = 0; w < s->words; w += 1)
                    {
                        for (uint64_t left = live_in[w]; left != 0; left &= left - 1)
                        {
                            const uint32_t v = s->global_values[w * 64 + (uint32_t)__builtin_ctzll(left)];
                            const uint32_t loc = s->resident_reg[v];
                            if (loc < 16u && (s->allocatable >> loc & 1) != 0 && (entered >> loc & 1) == 0 &&
                                !tier1_sweep_entry_contains(entry, entered, v))
                            {
                                entry[loc] = v;
                                entered |= UINT64_C(1) << loc;
                            }
                        }
                    }
                }
            }
        }
        for (uint32_t phi = function->block_offsets[successor]; phi < function->block_offsets[successor + 1] && function->op[phi] == IR_PHI; phi += 1)
        {
            if (s->plan->covered[phi] == 0 && (s->flags[phi] & BUSTER_TIER1_SWEEP_VALUE) != 0 &&
                !(latch_match && tier1_sweep_entry_contains(entry, entered, phi)))
            {
                uint32_t mem_target = BUSTER_IR_NONE;
                if (latch_match && s->def_next[phi] >= function->block_offsets[successor + 1])
                {
                    for (uint32_t tp = function->block_offsets[target]; mem_target == BUSTER_IR_NONE && tp < function->block_offsets[target + 1] && function->op[tp] == IR_PHI; tp += 1)
                    {
                        if (s->plan->covered[tp] == 0 && (s->flags[tp] & BUSTER_TIER1_SWEEP_PHI_MEMORY) != 0 &&
                            tier1_sweep_phi_operand(s->plan, tp, successor) == phi)
                        {
                            mem_target = tp;
                        }
                    }
                }
                if (mem_target != BUSTER_IR_NONE)
                {
                    tier1_sweep_phi_memory(s, successor, phi, mem_target);
                }
                else
                {
                    const uint32_t class = (s->flags[phi] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL;
                    const uint64_t candidates = s->allocatable & tier1_sweep_class_mask(class);
                    const uint64_t free = candidates & ~entered;
                    // Whether it asks for a callee-saved register (tier1_sweep_keeps, of the entry state).
                    const uint32_t pweb = s->has_phis && (s->off & BUSTER_TIER1_SWEEP_OFF_PHI_HINTS) == 0 ? s->phi_web[phi] : BUSTER_TIER1_SWEEP_NONE;
                    const bool web_loop_callee = class == BUSTER_TIER1_SWEEP_GENERAL && pweb != BUSTER_TIER1_SWEEP_NONE &&
                                                 (s->web_flags[pweb] & 1u) != 0 && (s->callee & free) != 0 && s->web_reg[pweb] == UINT8_MAX &&
                                                 s->cfg->successor_offsets[s->block + 1] - s->cfg->successor_offsets[s->block] == 1u;
                    const bool crosses = web_loop_callee || ((s->flags[phi] & BUSTER_TIER1_SWEEP_CROSSES) != 0 &&
                                         ((s->callee & s->used_callee & free) != 0 || tier1_sweep_worth_callee(s, phi) || (s->off & BUSTER_TIER1_SWEEP_OFF_WEIGHTS) != 0));
                    const uint64_t pref_mask = class == BUSTER_TIER1_SWEEP_GENERAL && crosses && (free & s->callee) != 0 ? (free & s->callee) : free;
                    const uint32_t left = tier1_sweep_phi_preferred_reg(s, successor, phi, true, pref_mask);
                    uint32_t victim = BUSTER_TIER1_SWEEP_NONE;
                    for (uint64_t rest = free == 0 && s->def_next[phi] < function->block_offsets[successor + 1] ? candidates : 0; rest != 0; rest &= rest - 1)
                    {
                        const uint32_t location = (uint32_t)__builtin_ctzll(rest);
                        const uint32_t holder = entry[location];
                        const bool other = !(function->op[holder] == IR_PHI && s->cfg->instruction_blocks[holder] == successor);
                        if (other)
                        {
                            const bool is_mirrored = (mirrored >> location & 1) != 0;
                            const bool cur_mirrored = victim != BUSTER_TIER1_SWEEP_NONE && (mirrored >> victim & 1) != 0;
                            if (victim == BUSTER_TIER1_SWEEP_NONE || (cur_mirrored && !is_mirrored) ||
                                (cur_mirrored == is_mirrored && tier1_sweep_saved(s, holder)))
                            {
                                victim = location;
                            }
                        }
                    }
                    // Its operand's/web's register where that is free and of the kind it asks for, else a free one of that kind,
                    // else its operand's, else any free one, else one a value live into the block gives up.
                    const uint64_t free_callee = free & s->callee;
                    const uint64_t paid_callee = free_callee & s->used_callee;
                    const uint64_t free_caller = free & ~s->callee;
                    const uint64_t quiet_caller = class == BUSTER_TIER1_SWEEP_GENERAL ? (free_caller & ~s->resident_mask) : free_caller;
                    const uint64_t preferred = crosses ? (paid_callee != 0 ? paid_callee : free_callee) : (quiet_caller != 0 ? quiet_caller : free_caller);
                    const bool reused = left != UINT8_MAX && (free >> left & 1) != 0;
                    const bool suits = reused && (!crosses || (s->callee >> left & 1) != 0 || (free & s->callee) == 0);
                    const uint32_t location = suits ? left : preferred != 0 ? (uint32_t)__builtin_ctzll(preferred) : reused ? left : free != 0 ? (uint32_t)__builtin_ctzll(free) : victim;
                    if (location != BUSTER_TIER1_SWEEP_NONE)
                    {
                        // A holder that gives its register up is in its slot as the block starts: every edge stores it there.
                        const uint32_t displaced = entry[location];
                        if (displaced != BUSTER_TIER1_SWEEP_NONE && (s->flags[displaced] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0)
                        {
                            const uint32_t id = s->global_ids[displaced];
                            tier1_sweep_home(s, displaced);
                            if (id != BUSTER_TIER1_SWEEP_NONE)
                            {
                                stored_in[id / 64] |= UINT64_C(1) << (id % 64);
                            }
                        }
                        entry[location] = phi;
                        entered |= UINT64_C(1) << location;
                        s->phi_register[phi] = (uint8_t)location;
                        if (s->has_phis && (s->off & BUSTER_TIER1_SWEEP_OFF_PHI_HINTS) == 0 && s->phi_web[phi] != BUSTER_TIER1_SWEEP_NONE)
                        {
                            s->web_reg[s->phi_web[phi]] = (uint8_t)location;
                        }
                        s->used_callee |= location < 16 ? (uint32_t)(s->callee >> location & 1) << location : 0;
                    }
                    else
                    {
                        tier1_sweep_phi_memory(s, successor, phi, BUSTER_IR_NONE);
                    }
                }
            }
        }
        if (pred_count > 1)
        {
            for (uint64_t left = entered; left != 0; left &= left - 1)
            {
                const uint32_t loc = (uint32_t)__builtin_ctzll(left);
                const uint32_t holder = entry[loc];
                const uint32_t id = holder < s->count ? s->global_ids[holder] : BUSTER_TIER1_SWEEP_NONE;
                if (id != BUSTER_TIER1_SWEEP_NONE && (s->always[id / 64] >> (id % 64) & 1) == 0)
                {
                    stored_in[id / 64] &= ~(UINT64_C(1) << (id % 64));
                }
            }
        }
        s->entry_held[successor] = entered;
        s->entry_set[successor] = 1;
    }
}

// The moves that make `successor`'s entry state from the state the current block ends with (the state itself is left
// as it is, for the block's other edges): each register's holder there from where it is now, a phi's from its operand;
// a phi in its slot stored; and every value the successor expects in its slot alone saved.
static void tier1_sweep_transfer(Tier1Sweep* s, uint32_t successor, Tier1SweepMoves* moves)
{
    const IrFunction* function = s->function;
    moves->count[0] = 0;
    moves->count[1] = 0;
    moves->recomputed = 0;
    moves->store_count = 0;
    moves->overflowed = false;
    if (s->entry_set[successor] == 0)
    {
        tier1_sweep_enter(s, successor);
    }
    const uint32_t* entry = s->entry + (uint64_t)successor * BUSTER_TIER1_SWEEP_LOCATIONS;
    for (uint64_t left = s->entry_held[successor]; left != 0; left &= left - 1)
    {
        const uint32_t location = (uint32_t)__builtin_ctzll(left);
        const uint32_t holder = entry[location];
        const bool phi = function->op[holder] == IR_PHI && s->cfg->instruction_blocks[holder] == successor;
        const uint32_t value = phi ? tier1_sweep_phi_operand(s->plan, holder, s->block) : holder;
        if (value < s->count)
        {
            tier1_sweep_move_from(s, moves, value, location);
        }
    }
    for (uint32_t phi = function->block_offsets[successor]; phi < function->block_offsets[successor + 1] && function->op[phi] == IR_PHI; phi += 1)
    {
        if (s->plan->covered[phi] == 0 && (s->flags[phi] & BUSTER_TIER1_SWEEP_PHI_MEMORY) != 0)
        {
            const uint32_t value = tier1_sweep_phi_operand(s->plan, phi, s->block);
            if (value < s->count)
            {
                tier1_sweep_move_from(s, moves, value, BUSTER_TIER1_SWEEP_SLOT + s->home[phi]);
            }
        }
    }
    // Each value the successor expects in its slot that this path has not stored is in a register here: stored on the
    // edge. (A holder live into the successor that it holds in no register is one of them.)
    const uint64_t* stored_in = &s->stored_in[(uint64_t)successor * s->words];
    for (uint32_t w = 0; w < s->words; w += 1)
    {
        for (uint64_t left = stored_in[w] & ~s->stored[w] & ~s->always[w]; left != 0; left &= left - 1)
        {
            const uint32_t value = s->global_values[w * 64 + (uint32_t)__builtin_ctzll(left)];
            if (s->registers[value] != UINT8_MAX)
            {
                const uint32_t def_block = s->cfg->instruction_blocks[value];
                const double f_cur = s->frequency[s->block];
                const double f_def = s->frequency[def_block];
                const uint32_t def_end = s->function->block_offsets[def_block + 1];
                const bool is_dispatch = def_end > s->function->block_offsets[def_block] &&
                                         s->function->op[def_end - 1] == IR_BR_INDIRECT &&
                                         s->cfg->successor_offsets[def_block + 1] - s->cfg->successor_offsets[def_block] > 1u;
                const uint32_t existing_cnt = s->val_lazy_count[value];
                const double existing_freq = (double)s->val_lazy_freq[value];
                const bool multi_spill = existing_cnt != 0u && ((s->loop_depth[s->block] > s->loop_depth[def_block] && existing_cnt >= 2u) || existing_freq + f_cur >= 0.75 * f_def);
                const bool promote = (s->anchor[value] >> BUSTER_TIER1_SWEEP_ANCHOR_SHIFT) != BUSTER_TIER1_SWEEP_ANCHOR_NONE &&
                                     ((s->off & BUSTER_TIER1_SWEEP_OFF_LAZY_STORES) != 0 ||
                                      (is_dispatch ? f_cur > f_def : (f_cur >= f_def || multi_spill)));
                if (promote)
                {
                    tier1_sweep_always(s, value, BUSTER_TIER1_SWEEP_AT_DEFINITION);
                }
                else if (moves->store_count < BUSTER_TIER1_SWEEP_LOCATIONS)
                {
                    tier1_sweep_home(s, value);
                    if (s->val_lazy_count[value] < UINT8_MAX)
                    {
                        s->val_lazy_count[value] += 1u;
                    }
                    s->val_lazy_freq[value] += (float)f_cur;
                    moves->stores[moves->store_count] = value;
                    moves->store_count += 1;
                }
                else
                {
                    BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, value);
                }
            }
            else
            {
                BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, value);
            }
        }
    }
    if (moves->overflowed)
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_LIMIT, BUSTER_IR_NONE);
    }
}

static bool tier1_sweep_moves_empty(const Tier1SweepMoves* moves)
{
    return moves->count[0] == 0 && moves->count[1] == 0 && moves->recomputed == 0 && moves->store_count == 0;
}

// One resolved move of `class`: between registers, a register and a slot or a temporary, or two of those through the
// class's scratch register.
static void tier1_sweep_move(Tier1Sweep* s, uint32_t class, uint32_t source, uint32_t destination)
{
    const uint32_t scratch = class == BUSTER_TIER1_SWEEP_VECTOR ? 32 + BUSTER_TIER1_SELECT_FLOAT_SCRATCH : BUSTER_TIER1_SELECT_SCRATCH;
    const bool from_memory = source >= BUSTER_TIER1_SWEEP_TEMPORARY;
    const bool to_memory = destination >= BUSTER_TIER1_SWEEP_TEMPORARY;
    const uint32_t source_kind = source >= BUSTER_TIER1_SWEEP_SLOT ? BUSTER_TIER1_SWEEP_PATCH_SLOT : BUSTER_TIER1_SWEEP_PATCH_TEMPORARY;
    const uint32_t source_index = source >= BUSTER_TIER1_SWEEP_SLOT ? source - BUSTER_TIER1_SWEEP_SLOT : class;
    const uint32_t destination_kind = destination >= BUSTER_TIER1_SWEEP_SLOT ? BUSTER_TIER1_SWEEP_PATCH_SLOT : BUSTER_TIER1_SWEEP_PATCH_TEMPORARY;
    const uint32_t destination_index = destination >= BUSTER_TIER1_SWEEP_SLOT ? destination - BUSTER_TIER1_SWEEP_SLOT : class;
    s->temporaries |= (from_memory && source < BUSTER_TIER1_SWEEP_SLOT) || (to_memory && destination < BUSTER_TIER1_SWEEP_SLOT) ? 1u << class : 0;
    if (from_memory)
    {
        tier1_sweep_memory(s, class, to_memory ? scratch : destination, true, source_kind, source_index);
        s->emitted->spill_loads += 1;
    }
    if (to_memory)
    {
        tier1_sweep_memory(s, class, from_memory ? scratch : source, false, destination_kind, destination_index);
    }
    if (!from_memory && !to_memory)
    {
        tier1_sweep_append(s, class == BUSTER_TIER1_SWEEP_VECTOR ? tier1_select_float_move((uint8_t)(destination & 15), (uint8_t)(source & 15)) : tier1_emit_move(source, destination, 8));
    }
    s->emitted->edge_moves += 1;
}

// An edge's moves as records: the stores, which read registers the moves have yet to write and write slots none of
// them reads; each class's as one parallel move (tier1_resolve_moves), through the class's scratch
// register where every place is a register and through its temporary slot otherwise; then the recomputations.
static void tier1_sweep_moves(Tier1Sweep* s, const Tier1SweepMoves* moves)
{
    for (uint32_t k = 0; k < moves->store_count && s->error == TIER1_EMIT_OK; k += 1)
    {
        const uint32_t value = moves->stores[k];
        const uint32_t location = s->registers[value];
        tier1_sweep_memory(s, location >= 32 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL, location, false, BUSTER_TIER1_SWEEP_PATCH_SLOT, s->home[value]);
        s->emitted->spill_stores += 1;
    }
    for (uint32_t class = 0; class < 2 && s->error == TIER1_EMIT_OK; class += 1)
    {
        if (moves->count[class] != 0)
        {
            bool memory = false;
            for (uint32_t m = 0; m < moves->count[class]; m += 1)
            {
                memory |= moves->sources[class][m] >= BUSTER_TIER1_SWEEP_TEMPORARY || moves->destinations[class][m] >= BUSTER_TIER1_SWEEP_TEMPORARY;
            }
            const uint32_t scratch = memory ? BUSTER_TIER1_SWEEP_TEMPORARY + class : class == BUSTER_TIER1_SWEEP_VECTOR ? 32 + BUSTER_TIER1_SELECT_FLOAT_SCRATCH : BUSTER_TIER1_SELECT_SCRATCH;
            const Tier1ParallelMoves parallel = { .sources = moves->sources[class], .destinations = moves->destinations[class], .count = moves->count[class], .scratch = scratch };
            const uint64_t mark = s->scratch->length;
            Tier1ResolvedMoves resolved = { 0 };
            const Tier1AllocationError moved = tier1_resolve_moves(&parallel, s->scratch, &resolved);
            if (moved != TIER1_ALLOCATION_OK)
            {
                BUSTER_TIER1_SWEEP_FAIL(s, moved == TIER1_ALLOCATION_CAPACITY ? TIER1_EMIT_MEMORY : TIER1_EMIT_ALLOCATION, BUSTER_IR_NONE);
            }
            for (uint32_t m = 0; moved == TIER1_ALLOCATION_OK && m < resolved.count; m += 1)
            {
                tier1_sweep_move(s, class, resolved.sources[m], resolved.destinations[m]);
            }
            arena_pop_to(s->scratch, mark);
        }
    }
    for (uint32_t k = 0; k < moves->recomputed && s->error == TIER1_EMIT_OK; k += 1)
    {
        const uint32_t value = moves->recomputed_values[k];
        const uint32_t destination = moves->recomputed_destinations[k];
        const uint32_t class = (s->flags[value] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL;
        const uint32_t scratch = class == BUSTER_TIER1_SWEEP_VECTOR ? 32 + BUSTER_TIER1_SELECT_FLOAT_SCRATCH : BUSTER_TIER1_SELECT_SCRATCH;
        const bool to_memory = destination >= BUSTER_TIER1_SWEEP_TEMPORARY;
        tier1_sweep_load(s, value, to_memory ? scratch : destination);
        if (to_memory)
        {
            tier1_sweep_memory(s, class, scratch, false, BUSTER_TIER1_SWEEP_PATCH_SLOT, destination - BUSTER_TIER1_SWEEP_SLOT);
        }
        s->emitted->edge_moves += 1;
    }
}

// A jump of `form` whose target waits for the finish: a block, or a stub (BUSTER_TIER1_EMIT_CFG_STUB with its number).
static void tier1_sweep_jump(Tier1Sweep* s, uint16_t form, uint32_t goal)
{
    Tier1EmitBuffer* buffer = &s->buffer;
    if (buffer->branch_count < buffer->branch_capacity && tier1_emit_append(buffer, (X86Instruction){ .form = form }))
    {
        buffer->branches[buffer->branch_count] = buffer->count - 1;
        buffer->targets[buffer->branch_count] = 0;
        s->pending_branches[s->pending] = buffer->branch_count;
        s->pending_goals[s->pending] = goal;
        s->pending += 1;
        buffer->branch_count += 1;
        s->emitted->jumps += 1;
    }
    else
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_MEMORY, BUSTER_IR_NONE);
    }
}

// A stub starts here: its number.
static uint32_t tier1_sweep_stub(Tier1Sweep* s)
{
    uint32_t stub = 0;
    if (s->stub_count < s->stub_capacity)
    {
        stub = s->stub_count;
        s->stub_first[stub] = s->buffer.count;
        s->stub_count += 1;
        s->emitted->edge_stubs += 1;
    }
    else
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_MEMORY, BUSTER_IR_NONE);
    }
    return stub;
}

// The block laid out immediately after `block` in the final emission order, or NONE.
static uint32_t tier1_sweep_next_block(const Tier1Sweep* s, uint32_t block)
{
    return s->layout_pos[block] + 1u < s->blocks ? s->layout[s->layout_pos[block] + 1u] : BUSTER_TIER1_SWEEP_NONE;
}

// The block's one edge: its moves, then a jump unless the successor is next.
static void tier1_sweep_branch(Tier1Sweep* s, uint32_t successor)
{
    Tier1SweepMoves moves;
    tier1_sweep_transfer(s, successor, &moves);
    tier1_sweep_moves(s, &moves);
    if (successor != tier1_sweep_next_block(s, s->block))
    {
        tier1_sweep_jump(s, X86_FORM_JMP_REL8, successor);
    }
}

// A conditional branch: its comparison's records (with optional [rsp + disp] operand fold), then its jumps and its edges'
// stubs.
static void tier1_sweep_conditional(Tier1Sweep* s, uint32_t node)
{
    const uint32_t block = s->block;
    const uint32_t first = s->function->block_offsets[block];
    const uint32_t end = s->function->block_offsets[block + 1];
    const uint32_t e_true = s->cfg->successor_offsets[block];
    const uint32_t t = s->cfg->successors[e_true];
    const uint32_t f = s->cfg->successors[e_true + 1];
    LinkReference reference = { 0 };
    bool referenced = false;
    uint32_t folded_value = BUSTER_IR_NONE;
    uint32_t folded_slot = BUSTER_IR_NONE;
    const bool folded = tier1_sweep_fold_operand(s, node, &folded_value, &folded_slot);
    tier1_sweep_operands_except(s, node, folded_value);
    uint32_t patch_kind = BUSTER_TIER1_SWEEP_PATCH_OBJECT;
    uint32_t patch_index = BUSTER_IR_NONE;
    const Tier1SelectRecords records = folded ? tier1_sweep_expand_folded(s, node, folded_value, folded_slot, &patch_kind, &patch_index) :
                                                tier1_sweep_expand(s, node, &reference, &referenced, &patch_index);
    const uint32_t compares = records.count >= 2 ? records.count - 2u : 0;
    const bool shaped = records.count >= 2 && (!referenced || reference.instruction < compares) && (!records.requested || records.request < compares);
    const uint16_t condition = shaped ? records.records[compares].form : X86_FORM_NONE;
    const uint16_t inverse = tier1_emit_cfg_inverse(condition);
    if (!shaped || inverse == X86_FORM_NONE)
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, node);
    }
    tier1_sweep_write(s, &records, compares, &reference, referenced, patch_kind, patch_index);
    tier1_sweep_advance(s, node);
    tier1_sweep_retire(s, node);
    Tier1SweepMoves moves_true;
    Tier1SweepMoves moves_false;
    tier1_sweep_transfer(s, t, &moves_true);
    tier1_sweep_transfer(s, f, &moves_false);
    const bool split_true = !tier1_sweep_moves_empty(&moves_true);
    const bool split_false = !tier1_sweep_moves_empty(&moves_false);
    const uint32_t next_block = tier1_sweep_next_block(s, block);
    const bool reverse = (split_true && !split_false) || (!split_true && !split_false && t == next_block) || (split_true && split_false && f == next_block);
    const uint32_t taken_block = reverse ? f : t;
    const uint32_t inline_block = reverse ? t : f;
    const bool taken_split = reverse ? split_false : split_true;
    const bool inline_split = reverse ? split_true : split_false;
    const Tier1SweepMoves* taken_moves = reverse ? &moves_false : &moves_true;
    const Tier1SweepMoves* inline_moves = reverse ? &moves_true : &moves_false;
    const uint32_t rpo_first = s->rpo_block_start[block];
    const uint32_t rpo_end = rpo_first + (end - first);
    s->node_pos = end > first ? 2u * rpo_end - 1u : 2u * rpo_first;
    if (s->error == TIER1_EMIT_OK)
    {
        const uint32_t taken_stub = s->stub_count + (inline_split ? 1u : 0u);
        tier1_sweep_jump(s, reverse ? inverse : condition, taken_split ? BUSTER_TIER1_EMIT_CFG_STUB | taken_stub : taken_block);
        if (inline_split)
        {
            tier1_sweep_stub(s);
            tier1_sweep_moves(s, inline_moves);
        }
        if (inline_block != next_block || taken_split)
        {
            tier1_sweep_jump(s, X86_FORM_JMP_REL8, inline_block);
        }
        if (taken_split)
        {
            const uint32_t stub = tier1_sweep_stub(s);
            if (stub != taken_stub)
            {
                BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, node);
            }
            tier1_sweep_moves(s, taken_moves);
            if (taken_block != next_block)
            {
                tier1_sweep_jump(s, X86_FORM_JMP_REL8, taken_block);
            }
        }
    }
}

// An indirect jump to more than one block: its jump, then a stub for each edge with moves, which its labels name.
static void tier1_sweep_indirect(Tier1Sweep* s, uint32_t node)
{
    const IrFunction* function = s->function;
    const IrCfg* cfg = s->cfg;
    const uint32_t block = s->block;
    const uint32_t first = function->block_offsets[block];
    const uint32_t end = function->block_offsets[block + 1];
    const uint32_t e_first = cfg->successor_offsets[block];
    const uint32_t edges = cfg->successor_offsets[block + 1] - e_first;
    const uint64_t mark = s->scratch->length;
    bool ok = true;
    Tier1SweepMoves* moves = ir_allocate_written(s->scratch, edges, sizeof(Tier1SweepMoves), &ok);
    uint32_t* goals = ir_allocate(s->scratch, s->blocks, 4, &ok);
    if (!ok)
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_MEMORY, node);
    }
    LinkReference reference = { 0 };
    bool referenced = false;
    uint32_t object = BUSTER_IR_NONE;
    tier1_sweep_operands(s, node);
    const Tier1SelectRecords records = tier1_sweep_expand(s, node, &reference, &referenced, &object);
    tier1_sweep_advance(s, node);
    tier1_sweep_retire(s, node);
    bool back = false;
    for (uint32_t e = 0; s->error == TIER1_EMIT_OK && e < edges; e += 1)
    {
        tier1_sweep_transfer(s, cfg->successors[e_first + e], &moves[e]);
        back |= edges >= 32 && s->layout_pos[cfg->successors[e_first + e]] <= s->layout_pos[block];
    }
    tier1_sweep_write(s, &records, records.count, &reference, referenced, BUSTER_TIER1_SWEEP_PATCH_OBJECT, object);
    const uint32_t after = s->buffer.count;
    const uint32_t rpo_first = s->rpo_block_start[block];
    const uint32_t rpo_end = rpo_first + (end - first);
    s->node_pos = end > first ? 2u * rpo_end - 1u : 2u * rpo_first;
    for (uint32_t e = 0; s->error == TIER1_EMIT_OK && e < edges; e += 1)
    {
        const uint32_t successor = cfg->successors[e_first + e];
        goals[successor] = successor;
        if (!tier1_sweep_moves_empty(&moves[e]))
        {
            goals[successor] = BUSTER_TIER1_EMIT_CFG_STUB | tier1_sweep_stub(s);
            tier1_sweep_moves(s, &moves[e]);
            tier1_sweep_jump(s, X86_FORM_JMP_REL8, successor);
        }
    }
    // Each label the jump may go to: its block, or its edge's stub. A label two jumps reach must be a block's.
    const bool list = function->b[node] != BUSTER_IR_NONE;
    const uint32_t listed = list ? function->c[node] : function->label_count;
    for (uint32_t i = 0; s->error == TIER1_EMIT_OK && i < listed; i += 1)
    {
        const uint32_t label = list ? function->extra[function->b[node] + i] : i;
        const uint32_t target = label < function->label_count ? function->labels[label] : BUSTER_IR_NONE;
        if (target < s->blocks)
        {
            const uint32_t goal = goals[target];
            const bool stubbed = (goal & BUSTER_TIER1_EMIT_CFG_STUB) != 0;
            const bool shared = s->label_owners[label] != 0 && (stubbed || (s->label_goals[label] & BUSTER_TIER1_EMIT_CFG_STUB) != 0);
            if (shared)
            {
                s->refusal = TIER1_SWEEP_LABELS;
                BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_UNSUPPORTED, node);
            }
            s->label_goals[label] = goal;
            s->label_owners[label] = 1;
        }
    }
    if (back)
    {
        s->emitted->dispatch_after = s->emitted->dispatch_after == 0 ? after : UINT32_MAX;
    }
    arena_pop_to(s->scratch, mark);
}

// The function's entry: each live parameter where the convention leaves it, a narrow one extended into its canonical
// storage as the CFG consumer's entry does, then each one past its class's registers loaded from its incoming slot.
// The entry block's state is theirs.
static void tier1_sweep_parameters(Tier1Sweep* s)
{
    const IrFunction* function = s->function;
    const uint32_t end = function->block_offsets[1];
    uint32_t* entry = s->entry;
    for (uint32_t location = 0; location < BUSTER_TIER1_SWEEP_LOCATIONS; location += 1)
    {
        entry[location] = BUSTER_TIER1_SWEEP_NONE;
        s->owner[location] = BUSTER_TIER1_SWEEP_NONE;
    }
    s->held = 0;
    s->block = 0;
    s->block_first[0] = 0;
    for (uint32_t pass = 0; pass < 2; pass += 1)
    {
        for (uint32_t node = 0; node < end && s->error == TIER1_EMIT_OK; node += 1)
        {
            const bool parameter = s->plan->covered[node] == 0 && tier1_select_entry_parameter(function, node) && (s->flags[node] & BUSTER_TIER1_SWEEP_VALUE) != 0 &&
                                   s->def_next[node] != BUSTER_TIER1_SWEEP_DEAD;
            const Tier1SelectPlace place = parameter ? tier1_select_parameter_place(function, function->a[node]) : (Tier1SelectPlace){ .kind = BUSTER_TIER1_PLACE_AGGREGATE };
            const uint32_t type = function->type[node];
            const uint32_t float_width = tier1_select_float_width(type);
            const bool signed_parameter = type == IR_I32 && s->plan->patterns[node].sign_result;
            if (parameter && pass == 0 && place.kind == BUSTER_TIER1_PLACE_GENERAL && place.index < BUSTER_ABI_INTEGER_ARGUMENTS)
            {
                const uint8_t reg = tier1_select_parameter_registers[place.index];
                const uint32_t narrow = type == IR_I1 || type == IR_I8 ? 1 : type == IR_I16 ? 2 : 0;
                if (narrow != 0 || signed_parameter)
                {
                    tier1_sweep_append(s, (X86Instruction){ .form = signed_parameter ? X86_FORM_MOVSXD_R64_RM32 : narrow == 1 ? X86_FORM_MOVZX_R32_RM8 : X86_FORM_MOVZX_R32_RM16, .reg = reg, .rm = reg });
                }
                entry[reg] = node;
            }
            else if (parameter && pass == 0 && place.kind == BUSTER_TIER1_PLACE_VECTOR)
            {
                entry[32 + place.index] = node;
            }
            else if (parameter && pass == 0 && place.kind != BUSTER_TIER1_PLACE_STACK)
            {
                s->refusal = TIER1_SWEEP_RECORDS;
                BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_UNSUPPORTED, node);
            }
            else if (parameter && pass == 1 && place.kind == BUSTER_TIER1_PLACE_STACK)
            {
                const uint32_t class = float_width != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL;
                const uint64_t candidates = s->allocatable & tier1_sweep_class_mask(class);
                uint64_t free = 0;
                for (uint64_t left = candidates; left != 0; left &= left - 1)
                {
                    const uint32_t location = (uint32_t)__builtin_ctzll(left);
                    free |= entry[location] == BUSTER_TIER1_SWEEP_NONE ? UINT64_C(1) << location : 0;
                }
                const bool crosses = (s->flags[node] & BUSTER_TIER1_SWEEP_CROSSES) != 0;
                const uint64_t preferred = crosses ? free & s->callee : free & ~s->callee;
                if (free != 0)
                {
                    const uint32_t location = preferred != 0 ? (uint32_t)__builtin_ctzll(preferred) : (uint32_t)__builtin_ctzll(free);
                    const uint16_t general_form = signed_parameter ? X86_FORM_MOVSXD_R64_RM32 : type == IR_I64 || type == IR_PTR ? X86_FORM_MOV_R64_RM64 : type == IR_I32 ? X86_FORM_MOV_R32_RM32 : type == IR_I16 ? X86_FORM_MOVZX_R32_RM16 : X86_FORM_MOVZX_R32_RM8;
                    const X86Instruction load = { .form = float_width != 0 ? tier1_select_float_forms(float_width)->load : general_form, .reg = (uint8_t)(location & 15), .rm = X86_REGISTER_RSP, .mode = BUSTER_X86_MEMORY_BASE };
                    tier1_sweep_append(s, load);
                    tier1_sweep_patch(s, s->buffer.count - 1, BUSTER_TIER1_SWEEP_PATCH_INCOMING, BUSTER_ABI_SLOT_BYTES * place.index);
                    entry[location] = node;
                    s->used_callee |= location < 16 ? (uint32_t)(s->callee >> location & 1) << location : 0;
                }
                else
                {
                    // More live stack parameters than registers: the CFG consumer's.
                    s->refusal = TIER1_SWEEP_FRAME;
                    BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_UNSUPPORTED, node);
                }
            }
        }
    }
    // A parameter that lives across calls and weighs more than a register's save and restore moves to a callee-saved
    // register here, once: in the register the convention gave it, each call would put it out and each read after
    // one load it.
    for (uint32_t k = 0; k < BUSTER_ABI_INTEGER_ARGUMENTS && s->error == TIER1_EMIT_OK && (s->off & BUSTER_TIER1_SWEEP_OFF_WEIGHTS) == 0; k += 1)
    {
        const uint32_t reg = tier1_select_parameter_registers[k];
        const uint32_t node = entry[reg];
        uint64_t free = 0;
        for (uint64_t left = s->callee & s->allocatable; left != 0; left &= left - 1)
        {
            free |= entry[__builtin_ctzll(left)] == BUSTER_TIER1_SWEEP_NONE ? UINT64_C(1) << __builtin_ctzll(left) : 0;
        }
        if (node != BUSTER_TIER1_SWEEP_NONE && free != 0 && (s->flags[node] & BUSTER_TIER1_SWEEP_CROSSES) != 0 &&
            ((s->call_weight[node] >= 0.75f && s->weight[node] > BUSTER_TIER1_SWEEP_SAVE_WEIGHT) ||
             (s->call_weight[node] >= 1.0f && s->hint[node] != reg && s->weight[node] >= 0.5f) ||
             (s->static_calls[node] >= 4u && s->static_reads[node] >= 5u)))
        {
            const uint32_t location = (uint32_t)__builtin_ctzll(free);
            tier1_sweep_append(s, tier1_emit_move(reg, location, 8));
            entry[location] = node;
            entry[reg] = BUSTER_TIER1_SWEEP_NONE;
            s->used_callee |= 1u << location;
        }
    }
    for (uint32_t location = 0; location < BUSTER_TIER1_SWEEP_LOCATIONS; location += 1)
    {
        const uint32_t node = entry[location];
        if (node != BUSTER_TIER1_SWEEP_NONE)
        {
            s->def_register[node] = (uint8_t)location;
            s->anchor[node] = BUSTER_TIER1_SWEEP_ANCHOR_ENTRY << BUSTER_TIER1_SWEEP_ANCHOR_SHIFT;
        }
    }
    uint64_t entered = 0;
    for (uint32_t location = 0; location < BUSTER_TIER1_SWEEP_LOCATIONS; location += 1)
    {
        entered |= entry[location] != BUSTER_TIER1_SWEEP_NONE ? UINT64_C(1) << location : 0;
    }
    s->entry_held[0] = entered;
    memset(s->stored_in, 0, (uint64_t)s->words * 8);
    s->entry_set[0] = 1;
}

// A block starts: its entry state becomes the registers' (every value in its slot where no emitted block set one), the
// values it reads take their first uses, and its phis are defined.
static void tier1_sweep_start(Tier1Sweep* s, uint32_t block)
{
    const IrFunction* function = s->function;
    uint32_t* entry = s->entry + (uint64_t)block * BUSTER_TIER1_SWEEP_LOCATIONS;
    s->block = block;
    s->block_first[block] = s->buffer.count;
    if (s->entry_set[block] == 0)
    {
        for (uint32_t location = 0; location < BUSTER_TIER1_SWEEP_LOCATIONS; location += 1)
        {
            entry[location] = BUSTER_TIER1_SWEEP_NONE;
        }
        const uint64_t* row = &s->live_in[(uint64_t)block * s->words];
        for (uint32_t w = 0; w < s->words; w += 1)
        {
            s->stored_in[(uint64_t)block * s->words + w] = row[w];
            for (uint64_t left = row[w]; left != 0; left &= left - 1)
            {
                tier1_sweep_home(s, s->global_values[w * 64 + (uint32_t)__builtin_ctzll(left)]);
            }
        }
        for (uint32_t phi = function->block_offsets[block]; phi < function->block_offsets[block + 1] && function->op[phi] == IR_PHI; phi += 1)
        {
            if (s->plan->covered[phi] == 0 && (s->flags[phi] & BUSTER_TIER1_SWEEP_VALUE) != 0)
            {
                tier1_sweep_always(s, phi, BUSTER_TIER1_SWEEP_PHI_MEMORY);
            }
        }
        s->entry_held[block] = 0;
        s->entry_set[block] = 1;
    }
    for (uint64_t left = s->held; left != 0; left &= left - 1)
    {
        s->registers[s->owner[__builtin_ctzll(left)]] = UINT8_MAX;
    }
    memcpy(s->owner, entry, sizeof(s->owner));
    memcpy(s->stored, &s->stored_in[(uint64_t)block * s->words], (uint64_t)s->words * 8);
    s->held = s->entry_held[block];
    for (uint64_t left = s->held; left != 0; left &= left - 1)
    {
        const uint32_t location = (uint32_t)__builtin_ctzll(left);
        const uint32_t holder = entry[location];
        s->registers[holder] = (uint8_t)location;
        s->next_use[holder] = tier1_sweep_out_distance(s, block, holder);
    }
    for (uint32_t k = s->first_offsets[2 * block]; k < s->first_offsets[2 * block + 1]; k += 1)
    {
        s->next_use[s->first_values[k]] = s->first_positions[k];
    }
    // The values the entry state defines: this block's phis, and at the function's entry its parameters.
    for (uint32_t location = 0; location < BUSTER_TIER1_SWEEP_LOCATIONS; location += 1)
    {
        const uint32_t holder = entry[location];
        const bool phi = holder != BUSTER_TIER1_SWEEP_NONE && function->op[holder] == IR_PHI && s->cfg->instruction_blocks[holder] == block;
        if (phi)
        {
            s->def_register[holder] = (uint8_t)location;
            s->anchor[holder] = BUSTER_TIER1_SWEEP_ANCHOR_BLOCK << BUSTER_TIER1_SWEEP_ANCHOR_SHIFT | block;
        }
        if (phi || (block == 0 && holder != BUSTER_TIER1_SWEEP_NONE))
        {
            s->next_use[holder] = s->def_next[holder];
            if (s->def_next[holder] == BUSTER_TIER1_SWEEP_DEAD)
            {
                tier1_sweep_release(s, location);
            }
        }
    }
}

// One block's nodes.
static void tier1_sweep_block(Tier1Sweep* s, uint32_t block)
{
    const IrFunction* function = s->function;
    const Tier1SelectPlan* plan = s->plan;
    const uint32_t first = function->block_offsets[block];
    const uint32_t end = function->block_offsets[block + 1];
    const uint32_t rpo_first = s->rpo_block_start[block];
    const uint32_t rpo_end = rpo_first + (end - first);
    const uint32_t e_first = s->cfg->successor_offsets[block];
    const uint32_t edges = s->cfg->successor_offsets[block + 1] - e_first;
    tier1_sweep_start(s, block);
    s->node_pos = 2u * rpo_first;
    s->block_branches[2 * block] = s->buffer.branch_count;
    s->block_exits[2 * block] = s->exit_count;
    s->block_references[2 * block] = s->emitted->reference_count;
    for (uint32_t node = first; node < end && s->error == TIER1_EMIT_OK; node += 1)
    {
        s->node_pos = 2u * (rpo_first + (node - first));
        const uint32_t op = function->op[node];
        const uint32_t rule = plan->covered[node] ? TIER1_RULE_NONE : plan->patterns[node].rule;
        const bool skipped = plan->covered[node] != 0 || op == IR_PHI || op == IR_PARAM || rule == TIER1_RULE_LIFETIME;
        if (skipped)
        {
            // Nothing: a covered node's value is its reader's, a phi's and a parameter's the entry state's.
        }
        else if (tier1_select_function_call(function, node))
        {
            tier1_sweep_call(s, node);
        }
        else if (op == IR_BR || ((op == IR_CBR || op == IR_BR_INDIRECT) && edges == 1))
        {
            // A branch with one successor reads nothing the jump needs: its operands' uses pass, then its edge.
            tier1_sweep_advance(s, node);
            tier1_sweep_retire(s, node);
            s->node_pos = end > first ? 2u * rpo_end - 1u : 2u * rpo_first;
            tier1_sweep_branch(s, s->cfg->successors[e_first]);
        }
        else if (op == IR_CBR)
        {
            tier1_sweep_conditional(s, node);
        }
        else if (op == IR_BR_INDIRECT)
        {
            tier1_sweep_indirect(s, node);
        }
        else if ((s->flags[node] & BUSTER_TIER1_SWEEP_RECOMPUTED) != 0)
        {
            // Computed where it is read (tier1_sweep_load), into the register its reader wants: no records here, and its
            // link's use passes.
            tier1_sweep_advance(s, node);
            tier1_sweep_retire(s, node);
            s->emitted->dropped_definitions += 1;
        }
        else if (tier1_select_fixed_registers(rule) != 0)
        {
            tier1_sweep_fixed(s, node);
        }
        else
        {
            tier1_sweep_node(s, node);
        }
        if (s->error != TIER1_EMIT_OK && s->error_node == BUSTER_IR_NONE)
        {
            s->error_node = node;
        }
    }
    s->block_end[block] = s->buffer.count;
    s->block_branches[2 * block + 1] = s->buffer.branch_count;
    s->block_references[2 * block + 1] = s->emitted->reference_count;
    s->block_exits[2 * block + 1] = s->exit_count;
}

// The finish's copy: the final buffer, the frame, each record's stores after it (`after`, a list through `next`) and
// a dispatch copy's before it (`before`, null where no copy has any), each old record's new index, each old branch slot's new one, and the exits written so far.
typedef struct Tier1SweepCopy Tier1SweepCopy;
struct Tier1SweepCopy
{
    Tier1EmitBuffer* final;
    const Tier1Frame* frame;
    const uint32_t* after;
    const uint32_t* before;
    const uint32_t* next;
    uint32_t* map;
    uint32_t* branch_new;
    const uint32_t* slot_item;
    uint32_t exits;
};

// The stores of the values listed from `head`, each from the register it is defined in to its slot.
static void tier1_sweep_stores(Tier1Sweep* s, Tier1SweepCopy* copy, uint32_t head)
{
    const Tier1Frame* frame = copy->frame;
    for (uint32_t value = head; value != BUSTER_TIER1_SWEEP_NONE && s->error == TIER1_EMIT_OK; value = copy->next[value])
    {
        const uint32_t location = s->def_register[value];
        const uint32_t raw_slot = s->home[value];
        const uint32_t item = raw_slot < s->slot_count ? copy->slot_item[raw_slot] : BUSTER_TIER1_SWEEP_NONE;
        const X86Instruction store = {
            .displacement = item < frame->count ? frame->offset[item] : 0,
            .reg = (uint8_t)(location & 15),
            .rm = (uint8_t)frame->base_register,
            .mode = BUSTER_X86_MEMORY_BASE,
            .form = location >= 32 ? tier1_select_class_forms(raw_slot < s->slot_count && s->slot_wide[raw_slot] != 0 ? 16 : 8, s->encoding)->store : X86_FORM_MOV_RM64_R64,
        };
        if (item >= frame->count || !tier1_emit_append(copy->final, store))
        {
            BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_MEMORY, value);
        }
    }
}

// The body's records [first, past) into the final buffer, with their branch slots [branch, branch_past) and exits
// [exit, exit_past): a return's epilogue before its ret, each record's stores after it, and its branch slot where it
// has one that the dispatch copies left.
static void tier1_sweep_copy(Tier1Sweep* s, Tier1SweepCopy* copy, uint32_t first, uint32_t past, uint32_t branch, uint32_t branch_past, uint32_t exit, uint32_t exit_past)
{
    Tier1EmitBuffer* final = copy->final;
    for (uint32_t i = first; i < past && s->error == TIER1_EMIT_OK; i += 1)
    {
        const bool returns = exit < exit_past && s->exits[exit] == i;
        if (returns && tier1_frame_emit(copy->frame, true, final) != TIER1_FRAME_EMIT_OK)
        {
            BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_FRAME, BUSTER_IR_NONE);
        }
        if (copy->before != NULL && copy->before[i] != BUSTER_TIER1_SWEEP_NONE)
        {
            tier1_sweep_stores(s, copy, copy->before[i]);
        }
        copy->map[i] = final->count;
        if (!tier1_emit_append(final, s->buffer.records[i]))
        {
            BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_MEMORY, BUSTER_IR_NONE);
        }
        if (returns)
        {
            s->emitted->exits[copy->exits] = final->count - 1;
            copy->exits += 1;
            exit += 1;
        }
        while (branch < branch_past && s->buffer.branches[branch] == i)
        {
            const bool kept = s->buffer.targets[branch] != UINT32_MAX && final->branch_count < final->branch_capacity;
            copy->branch_new[branch] = kept ? final->branch_count : UINT32_MAX;
            if (kept)
            {
                final->branches[final->branch_count] = final->count - 1;
                final->targets[final->branch_count] = 0;
                final->branch_count += 1;
            }
            branch += 1;
        }
        tier1_sweep_stores(s, copy, copy->after[i]);
    }
}

// Reassigns offsets within a single uniform (stride, alignment) class so the hottest physical slots sit at the
// lowest RSP displacements (preferring [rsp + 0..127] disp8 encodings).
static void tier1_sweep_order_class_slots(const Tier1Sweep* s, const uint32_t* sizes, const uint32_t* alignments, const float* item_hotness, uint32_t items, uint32_t target_bytes, Tier1Frame* frame)
{
    const uint32_t slot_cap = frame->slot_count;
    const uint64_t mark = s->scratch->length;
    bool ok = slot_cap > 1;
    float* phys_weight = ok ? ir_allocate(s->scratch, (uint64_t)slot_cap + 1, sizeof(float), &ok) : NULL;
    int32_t* new_offset = ok ? ir_allocate_written(s->scratch, (uint64_t)slot_cap + 1, 4, &ok) : NULL;
    uint8_t* phys_in_class = ok ? ir_allocate(s->scratch, (uint64_t)slot_cap + 1, 1, &ok) : NULL;
    int32_t* sorted_offsets = ok ? ir_allocate_written(s->scratch, (uint64_t)slot_cap + 1, 4, &ok) : NULL;
    uint32_t* sorted_phys = ok ? ir_allocate_written(s->scratch, (uint64_t)slot_cap + 1, 4, &ok) : NULL;
    uint32_t n = 0;
    for (uint32_t i = 0; ok && i < items; i += 1)
    {
        const uint32_t align = alignments[i];
        const uint32_t stride = (sizes[i] + align - 1u) & ~(align - 1u);
        if (align == target_bytes && stride == target_bytes)
        {
            const uint32_t phys = frame->slot[i];
            if (phys < slot_cap)
            {
                if (phys_in_class[phys] == 0)
                {
                    phys_in_class[phys] = 1;
                    sorted_offsets[n] = frame->offset[i];
                    sorted_phys[n] = phys;
                    n += 1;
                }
                phys_weight[phys] += item_hotness[i];
            }
        }
    }
    if (ok && n > 1)
    {
        uint32_t gap = 1;
        while (gap < n / 3u)
        {
            gap = gap * 3u + 1u;
        }
        for (; gap > 0; gap /= 3u)
        {
            for (uint32_t i = gap; i < n; i += 1)
            {
                const int32_t off_key = sorted_offsets[i];
                uint32_t j = i;
                while (j >= gap && sorted_offsets[j - gap] > off_key)
                {
                    sorted_offsets[j] = sorted_offsets[j - gap];
                    j -= gap;
                }
                sorted_offsets[j] = off_key;

                const uint32_t p_key = sorted_phys[i];
                const float w_key = phys_weight[p_key];
                uint32_t k = i;
                while (k >= gap)
                {
                    const uint32_t prev = sorted_phys[k - gap];
                    const float prev_w = phys_weight[prev];
                    if (prev_w > w_key || (prev_w == w_key && prev < p_key))
                    {
                        break;
                    }
                    sorted_phys[k] = prev;
                    k -= gap;
                }
                sorted_phys[k] = p_key;
            }
        }
        for (uint32_t r = 0; r < n; r += 1)
        {
            new_offset[sorted_phys[r]] = sorted_offsets[r];
        }
        for (uint32_t i = 0; i < items; i += 1)
        {
            const uint32_t phys = frame->slot[i];
            if (phys < slot_cap && phys_in_class[phys] != 0)
            {
                frame->offset[i] = new_offset[phys];
            }
        }
    }
    arena_pop_to(s->scratch, mark);
}

static void tier1_sweep_lifetime_group(const Tier1Sweep* s, const Tier1LifetimeMarker* markers, uint32_t count, uint32_t group,
                                       Tier1LifetimeRow* rows, uint32_t* stamps, uint32_t* work, uint32_t* starts, uint32_t* ends)
{
    const IrFunction* function = s->function;
    uint32_t queued = 0;
    for (uint32_t i = 0; i < count; i += 1)
    {
        const uint32_t block = markers[i].block;
        const uint32_t node = markers[i].node;
        const uint32_t bit_index = function->a[node] % BUSTER_DATAFLOW_VECTOR_BITS;
        const uint32_t word = bit_index / 64;
        const uint64_t bit = UINT64_C(1) << (bit_index % 64);
        Tier1LifetimeRow* row = tier1_emit_lifetime_row(rows, stamps, group, block);
        uint64_t* seen = (uint64_t*)&row->seen;
        if ((seen[word] & bit) == 0)
        {
            seen[word] |= bit;
            if (function->b[node] == 0)
            {
                if (_mm512_test_epi64_mask(row->pending, row->pending) == 0)
                {
                    work[queued++] = block;
                }
                ((uint64_t*)&row->pending)[word] |= bit;
            }
        }
    }
    const uint32_t* const offsets = s->cfg->successor_offsets;
    const uint32_t* const successors = s->cfg->successors;
    while (queued != 0)
    {
        const uint32_t block = work[--queued];
        const __m512i delta = rows[block].pending;
        rows[block].pending = _mm512_setzero_si512();
        uint32_t low = UINT32_MAX;
        uint32_t high = 2u * (s->rpo_block_start[block] + (function->block_offsets[block + 1] - function->block_offsets[block]));
        for (uint32_t edge = offsets[block]; edge < offsets[block + 1]; edge += 1)
        {
            const uint32_t next = successors[edge];
            const uint32_t entry = 2u * s->rpo_block_start[next];
            low = entry < low ? entry : low;
            high = entry + 1u > high ? entry + 1u : high;
            Tier1LifetimeRow* row = tier1_emit_lifetime_row(rows, stamps, group, next);
            const __m512i fresh = _mm512_andnot_si512(row->seen, delta);
            if (_mm512_test_epi64_mask(fresh, fresh) != 0)
            {
                if (_mm512_test_epi64_mask(row->pending, row->pending) == 0)
                {
                    work[queued++] = next;
                }
                row->seen = _mm512_or_si512(row->seen, fresh);
                row->pending = _mm512_or_si512(row->pending, fresh);
            }
        }
        for (uint32_t word = 0; word < BUSTER_DATAFLOW_VECTOR_WORDS; word += 1)
        {
            for (uint64_t bits = (uint64_t)delta[word]; bits != 0; bits &= bits - 1)
            {
                const uint32_t slot = group * BUSTER_DATAFLOW_VECTOR_BITS + word * 64 + (uint32_t)__builtin_ctzll(bits);
                starts[slot] = low < starts[slot] ? low : starts[slot];
                ends[slot] = high > ends[slot] ? high : ends[slot];
            }
        }
    }
}

static bool tier1_sweep_lifetimes(const Tier1Sweep* s, uint32_t* starts, uint32_t* ends, uint32_t full_end)
{
    const uint64_t saved = s->scratch->length;
    const IrFunction* function = s->function;
    const uint32_t objects = function->slot_count;
    const uint32_t blocks = s->blocks;
    const uint32_t instructions = function->instruction_count;
    const uint32_t groups = (uint32_t)(((uint64_t)objects + BUSTER_DATAFLOW_VECTOR_BITS - 1) / BUSTER_DATAFLOW_VECTOR_BITS);
    bool ok = true;
    uint32_t* offsets = ir_allocate(s->scratch, groups, sizeof(uint32_t), &ok);
    uint32_t count = 0;
    for (uint32_t node = 0; ok && objects != 0 && node < instructions; node += 1)
    {
        if (function->op[node] == IR_LIFETIME && function->a[node] < objects)
        {
            offsets[function->a[node] / BUSTER_DATAFLOW_VECTOR_BITS] += 1;
            count += 1;
        }
    }
    if (ok && count != 0)
    {
        Tier1LifetimeMarker* markers = arena_push_array(s->scratch, count, sizeof(*markers), _Alignof(Tier1LifetimeMarker));
        Tier1LifetimeRow* rows = arena_push_array(s->scratch, blocks, sizeof(*rows), _Alignof(Tier1LifetimeRow));
        uint32_t* work = arena_push_array(s->scratch, blocks, sizeof(*work), _Alignof(uint32_t));
        uint32_t* stamps = ir_allocate(s->scratch, blocks, sizeof(*stamps), &ok);
        ok = ok && markers != NULL && rows != NULL && work != NULL;
        if (ok)
        {
            memset(starts, 0xff, (uint64_t)objects * sizeof(*starts));
            memset(ends, 0, (uint64_t)objects * sizeof(*ends));
            for (uint32_t group = 1; group < groups; group += 1)
            {
                offsets[group] += offsets[group - 1];
            }
            for (uint32_t b = 0; b < blocks; b += 1)
            {
                const uint32_t first = function->block_offsets[b];
                const uint32_t end = function->block_offsets[b + 1];
                const uint32_t rpo_first = s->rpo_block_start[b];
                for (uint32_t node = first; node < end; node += 1)
                {
                    if (function->op[node] == IR_LIFETIME && function->a[node] < objects)
                    {
                        const uint32_t slot = function->a[node];
                        const uint32_t position = 2u * (rpo_first + (node - first));
                        starts[slot] = function->b[node] == 0 && position < starts[slot] ? position : starts[slot];
                        ends[slot] = position + 1u > ends[slot] ? position + 1u : ends[slot];
                        markers[--offsets[slot / BUSTER_DATAFLOW_VECTOR_BITS]] = (Tier1LifetimeMarker){ .block = b, .node = node };
                    }
                }
            }
            for (uint32_t group = 0; group < groups; group += 1)
            {
                const uint32_t end = group + 1 < groups ? offsets[group + 1] : count;
                if (end != offsets[group])
                {
                    tier1_sweep_lifetime_group(s, markers + offsets[group], end - offsets[group], group, rows, stamps, work, starts, ends);
                }
            }
        }
    }
    for (uint32_t slot = 0; ok && slot < objects; slot += 1)
    {
        if (count == 0 || starts[slot] == UINT32_MAX)
        {
            starts[slot] = 0;
            ends[slot] = full_end;
        }
        else if (ends[slot] <= starts[slot])
        {
            ends[slot] = starts[slot] + 1u;
        }
    }
    arena_pop_to(s->scratch, saved);
    return ok;
}

// The finish: see the header.
static void tier1_sweep_finish(Tier1Sweep* s)
{
    const IrFunction* function = s->function;
    Tier1EmitResult* emitted = s->emitted;
    Tier1SelectCode* code = &emitted->code;
    const uint32_t count = s->count;
    const uint32_t blocks = s->blocks;
    const uint32_t old_count = s->buffer.count;
    bool ok = true;
    tier1_select_requests_flush(&s->requests, s->buffer.records);
    // The frame: the values' slots with real [val_min_pos, val_max_pos) lifetimes, then temporaries and frame objects
    // covering [0, 2*count+2) so they never alias any colored spill slot.
    const uint32_t temporaries = (uint32_t)__builtin_popcount(s->temporaries);
    uint32_t* slot_item = ir_allocate_written(s->scratch, (uint64_t)s->slot_count + 1, 4, &ok);
    uint32_t live_slots = 0;
    for (uint32_t slot = 0; ok && slot < s->slot_count; slot += 1)
    {
        if (s->slot_referenced[slot] != 0)
        {
            slot_item[slot] = live_slots;
            live_slots += 1;
        }
        else
        {
            slot_item[slot] = BUSTER_TIER1_SWEEP_NONE;
        }
    }
    const uint32_t items = live_slots + temporaries + function->slot_count;
    const uint32_t full_end = 2u * count + 2u;
    const bool color_slots = (s->off & BUSTER_TIER1_SWEEP_OFF_SLOT_COLOR) == 0;
    uint32_t* starts = ir_allocate(s->scratch, (uint64_t)items + 1, 4, &ok);
    uint32_t* ends = ir_allocate(s->scratch, (uint64_t)items + 1, 4, &ok);
    uint32_t* sizes = ir_allocate(s->scratch, (uint64_t)items + 1, 4, &ok);
    uint32_t* alignments = ir_allocate(s->scratch, (uint64_t)items + 1, 4, &ok);
    float* item_hotness = ir_allocate_written(s->scratch, (uint64_t)items + 1, sizeof(float), &ok);
    uint32_t header_count = 0;
    uint32_t* hdr_blocks = NULL;
    uint32_t* hdr_start = NULL;
    uint32_t* hdr_end = NULL;
    if (ok && color_slots && s->has_loops)
    {
        for (uint32_t b = 0; b < blocks; b += 1)
        {
            header_count += s->loop_end[b] != 0 ? 1u : 0u;
        }
        if (header_count != 0)
        {
            hdr_blocks = ir_allocate(s->scratch, (uint64_t)header_count + 1, 4, &ok);
            hdr_start = ir_allocate(s->scratch, (uint64_t)header_count + 1, 4, &ok);
            hdr_end = ir_allocate(s->scratch, (uint64_t)header_count + 1, 4, &ok);
            uint32_t h = 0;
            for (uint32_t b = 0; ok && b < blocks; b += 1)
            {
                if (s->loop_end[b] != 0)
                {
                    const uint32_t tail_b = s->order[s->loop_end[b] - 1];
                    const uint32_t tail_len = function->block_offsets[tail_b + 1] - function->block_offsets[tail_b];
                    hdr_blocks[h] = b;
                    hdr_start[h] = 2u * s->rpo_block_start[b];
                    hdr_end[h] = 2u * (s->rpo_block_start[tail_b] + tail_len);
                    h += 1;
                }
            }
        }
    }
    for (uint32_t slot = 0; ok && slot < s->slot_count; slot += 1)
    {
        const uint32_t item = slot_item[slot];
        if (item != BUSTER_TIER1_SWEEP_NONE)
        {
            const uint32_t value = s->slot_value[slot];
            if (color_slots)
            {
                const bool is_phi_mem = (s->flags[value] & BUSTER_TIER1_SWEEP_PHI_MEMORY) != 0 || s->slot_members[slot] > 1u;
                const bool is_at_def = (s->flags[value] & BUSTER_TIER1_SWEEP_AT_DEFINITION) != 0;
                const bool full_span = is_phi_mem || s->slot_min_pos[slot] >= s->slot_max_pos[slot];
                uint32_t start = (full_span || is_at_def) ? s->val_min_pos[value] : s->slot_min_pos[slot];
                uint32_t end = full_span ? s->val_max_pos[value] : s->slot_max_pos[slot];
                if (!full_span && header_count != 0 && s->global_ids[value] != BUSTER_TIER1_SWEEP_NONE)
                {
                    bool changed = true;
                    while (changed)
                    {
                        changed = false;
                        for (uint32_t h = 0; h < header_count; h += 1)
                        {
                            if (hdr_start[h] < end && hdr_end[h] > start && tier1_sweep_live_in(s, hdr_blocks[h], value))
                            {
                                if (hdr_start[h] < start)
                                {
                                    start = hdr_start[h] < s->val_min_pos[value] ? s->val_min_pos[value] : hdr_start[h];
                                    changed = true;
                                }
                                if (hdr_end[h] > end)
                                {
                                    end = hdr_end[h] > s->val_max_pos[value] ? s->val_max_pos[value] : hdr_end[h];
                                    changed = true;
                                }
                            }
                        }
                    }
                }
                if (!full_span && start < s->val_min_pos[value])
                {
                    start = s->val_min_pos[value];
                }
                if (!full_span && end > s->val_max_pos[value])
                {
                    end = s->val_max_pos[value];
                }
                starts[item] = start;
                ends[item] = end > start ? end : start + 1u;
            }
            else
            {
                starts[item] = 0;
                ends[item] = 1;
            }
            const bool wide = s->slot_wide[slot] != 0;
            sizes[item] = wide ? 16 : 8;
            alignments[item] = wide ? 16 : 8;
            item_hotness[item] = s->slot_hotness[slot] + ((s->flags[value] & BUSTER_TIER1_SWEEP_AT_DEFINITION) != 0 ? (float)s->frequency[s->cfg->instruction_blocks[value]] : 0.0f);
        }
    }
    for (uint32_t i = live_slots; ok && i < items; i += 1)
    {
        const bool object = i >= live_slots + temporaries;
        const IrSlot* slot = object ? &function->slots[i - live_slots - temporaries] : NULL;
        starts[i] = 0;
        ends[i] = color_slots ? full_end : 1;
        // A class's temporary (the general class's first): 16 bytes for a vector, 8 for any other.
        const bool wide = !object && s->wide && (s->temporaries >> BUSTER_TIER1_SWEEP_VECTOR & 1) != 0 && i == live_slots + temporaries - 1;
        sizes[i] = object ? (slot->size != 0 ? (uint32_t)slot->size : 1) : wide ? 16 : 8;
        alignments[i] = object ? (slot->alignment != 0 ? slot->alignment : 1) : wide ? 16 : 8;
        item_hotness[i] = object ? s->object_hotness[i - live_slots - temporaries] : 1.0f;
    }
    if (ok && color_slots && function->slot_count != 0)
    {
        ok = tier1_sweep_lifetimes(s, starts + live_slots + temporaries, ends + live_slots + temporaries, full_end);
    }
    const AbiCall call_abi = { .stack_bytes = s->outgoing_bytes, .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2 };
    const Tier1FrameRequest request = {
        .slots = { .start = starts, .end = ends, .size = sizes, .alignment = alignments, .count = items, .column_count = items },
        .calls = &call_abi,
        .call_count = s->call_count != 0,
        .used_callee_saved = s->used_callee,
        .flags = tier1_emit_cfg_frame_flags(function, s->options, s->call_count != 0),
    };
    if (ok && s->error == TIER1_EMIT_OK)
    {
        const Tier1FrameError framed = tier1_frame_plan(&request, s->output, s->scratch, &emitted->frame);
        tier1_emit_diagnose(s->options, TIER1_EMIT_CAUSE_FRAME, framed);
        if (framed != TIER1_FRAME_OK)
        {
            BUSTER_TIER1_SWEEP_FAIL(s, framed == TIER1_FRAME_CAPACITY ? TIER1_EMIT_MEMORY : framed == TIER1_FRAME_OVERFLOW ? TIER1_EMIT_LIMIT : TIER1_EMIT_FRAME, BUSTER_IR_NONE);
        }
    }
    Tier1Frame* frame = &emitted->frame;
    const bool based = frame->base_register == X86_REGISTER_RSP && !frame->realigned;
    if (ok && s->error == TIER1_EMIT_OK && !based)
    {
        s->refusal = TIER1_SWEEP_FRAME;
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_UNSUPPORTED, BUSTER_IR_NONE);
    }
    uint32_t colored_spills = live_slots;
    if (ok && s->error == TIER1_EMIT_OK && color_slots && live_slots != 0 && frame->slot_count != 0)
    {
        const uint64_t seen_mark = s->scratch->length;
        bool seen_ok = true;
        uint8_t* seen_slot = ir_allocate(s->scratch, (uint64_t)frame->slot_count + 1, 1, &seen_ok);
        if (seen_ok)
        {
            uint32_t unique = 0;
            for (uint32_t i = 0; i < live_slots; i += 1)
            {
                const uint32_t phys = frame->slot[i];
                if (phys < frame->slot_count && seen_slot[phys] == 0)
                {
                    seen_slot[phys] = 1;
                    unique += 1;
                }
            }
            colored_spills = unique;
        }
        arena_pop_to(s->scratch, seen_mark);
    }
    if (ok && s->error == TIER1_EMIT_OK && color_slots && colored_spills > 1 && frame->slot_count > 1)
    {
        tier1_sweep_order_class_slots(s, sizes, alignments, item_hotness, items, 8u, frame);
        tier1_sweep_order_class_slots(s, sizes, alignments, item_hotness, items, 16u, frame);
    }
    // The places: a slot's, a temporary's and an object's offsets from the frame's base; an incoming slot's past the
    // return address, from rbp where the frame keeps it (tier1_emit_cfg_incoming).
    const uint64_t pushed = 8 * (uint64_t)__builtin_popcount(frame->saved_registers);
    const uint64_t above = frame->frame_pointer ? 16 : (uint64_t)frame->stack_adjust_bytes + pushed + 8;
    for (uint32_t p = 0; ok && s->error == TIER1_EMIT_OK && p < s->patch_count; p += 1)
    {
        const Tier1SweepPatch patch = s->patches[p];
        X86Instruction* record = &s->buffer.records[patch.record];
        const uint32_t temporary = patch.kind == BUSTER_TIER1_SWEEP_PATCH_TEMPORARY ? (uint32_t)__builtin_popcount(s->temporaries & ((1u << patch.index) - 1)) : 0;
        const uint32_t item = patch.kind == BUSTER_TIER1_SWEEP_PATCH_SLOT ? (patch.index < s->slot_count ? slot_item[patch.index] : BUSTER_TIER1_SWEEP_NONE) :
                              patch.kind == BUSTER_TIER1_SWEEP_PATCH_TEMPORARY ? live_slots + temporary : live_slots + temporaries + patch.index;
        const bool incoming = patch.kind == BUSTER_TIER1_SWEEP_PATCH_INCOMING;
        const int64_t offset = incoming ? (int64_t)(above + patch.index) : item < frame->count ? (int64_t)frame->offset[item] : INT64_MAX;
        const int64_t displacement = offset + record->displacement;
        if (displacement >= INT32_MIN && displacement <= INT32_MAX && offset != INT64_MAX)
        {
            record->displacement = (int32_t)displacement;
            record->rm = incoming && frame->frame_pointer ? X86_REGISTER_RBP : (uint8_t)frame->base_register;
        }
        else
        {
            BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_FRAME, BUSTER_IR_NONE);
        }
    }
    // Each value's store, by where it goes.
    uint32_t* after = ir_allocate_written(s->scratch, (uint64_t)old_count + 1, 4, &ok);
    uint32_t* at_block = ir_allocate_written(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    uint32_t* next = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
    uint32_t at_entry = BUSTER_TIER1_SWEEP_NONE;
    uint32_t stores = 0;
    if (ok)
    {
        memset(after, 0xff, ((uint64_t)old_count + 1) * 4);
        memset(at_block, 0xff, ((uint64_t)blocks + 1) * 4);
    }
    for (uint32_t k = count; ok && s->error == TIER1_EMIT_OK && k > 0; k -= 1)
    {
        const uint32_t value = k - 1;
        const uint8_t flags = s->flags[value];
        if ((flags & BUSTER_TIER1_SWEEP_AT_DEFINITION) != 0 && (flags & (BUSTER_TIER1_SWEEP_RECOMPUTED | BUSTER_TIER1_SWEEP_PHI_MEMORY)) == 0)
        {
            const uint32_t kind = s->anchor[value] >> BUSTER_TIER1_SWEEP_ANCHOR_SHIFT;
            const uint32_t index = s->anchor[value] & BUSTER_TIER1_SWEEP_ANCHOR_INDEX;
            const uint32_t raw_slot = s->home[value];
            uint32_t* head = kind == BUSTER_TIER1_SWEEP_ANCHOR_AFTER ? &after[index] : kind == BUSTER_TIER1_SWEEP_ANCHOR_BLOCK ? &at_block[index] : &at_entry;
            // A value some path needs in memory that no block defines (an unreachable reader's), or whose slot no reader uses: nothing to store.
            if (kind != BUSTER_TIER1_SWEEP_ANCHOR_NONE && raw_slot < s->slot_count && s->slot_referenced[raw_slot] != 0)
            {
                next[value] = *head;
                *head = value;
                stores += 1;
            }
        }
    }
    // Each jump to a block that is one indirect jump of a register takes a copy of it (tier1_emit_cfg_dispatch), with
    // the stores that go at that block's start before it.
    uint32_t copies = 0;
    uint32_t* before = NULL;
    for (uint32_t k = 0; ok && s->error == TIER1_EMIT_OK && k < s->pending; k += 1)
    {
        const uint32_t goal = s->pending_goals[k];
        const uint32_t branch = s->pending_branches[k];
        const uint32_t record = s->buffer.branches[branch];
        const bool block = (goal & BUSTER_TIER1_EMIT_CFG_STUB) == 0 && goal < blocks;
        const uint32_t first = block ? s->block_first[goal] : UINT32_MAX;
        const uint32_t past = block ? s->block_end[goal] : 0;
        if (block && first < past && s->buffer.records[record].form == X86_FORM_JMP_REL8 && s->buffer.records[first].form == X86_FORM_JMP_RM64 && s->buffer.records[first].mode == 0)
        {
            if (at_block[goal] != BUSTER_TIER1_SWEEP_NONE && before == NULL)
            {
                before = ir_allocate_written(s->scratch, (uint64_t)old_count + 1, 4, &ok);
                if (before != NULL)
                {
                    memset(before, 0xff, ((uint64_t)old_count + 1) * 4);
                }
            }
            if (at_block[goal] != BUSTER_TIER1_SWEEP_NONE && before != NULL)
            {
                before[record] = at_block[goal];
                for (uint32_t value = at_block[goal]; value != BUSTER_TIER1_SWEEP_NONE; value = next[value])
                {
                    stores += 1;
                }
            }
            if (ok)
            {
                s->buffer.records[record] = s->buffer.records[first];
                s->buffer.targets[branch] = UINT32_MAX;
                copies += 1;
            }
        }
    }
    emitted->jumps -= copies;
    emitted->dispatch_copies = copies;
    // The copy.
    const uint64_t capacity = (uint64_t)old_count + stores + BUSTER_TIER1_FRAME_EMIT_RECORDS * ((uint64_t)s->exit_count + 1) + 1;
    const uint64_t branch_capacity = (uint64_t)s->buffer.branch_count + BUSTER_TIER1_FRAME_EMIT_BRANCHES * ((uint64_t)s->exit_count + 1) + 1;
    const uint64_t event_capacity = BUSTER_TIER1_FRAME_EMIT_EVENTS * ((uint64_t)s->exit_count + 1);
    ok = ok && capacity <= UINT32_MAX;
    Tier1EmitBuffer final = { .capacity = (uint32_t)capacity, .branch_capacity = (uint32_t)branch_capacity, .event_capacity = (uint32_t)event_capacity };
    final.records = ir_allocate_written(s->output, capacity, sizeof(X86Instruction), &ok);
    final.branches = ir_allocate_written(s->output, branch_capacity, 4, &ok);
    final.targets = ir_allocate_written(s->output, branch_capacity, 4, &ok);
    final.events = ir_allocate(s->output, event_capacity, sizeof(EmissionFrameEvent), &ok);
    code->cost_ids = ir_allocate(s->output, capacity, 1, &ok);
    code->node_first = ir_allocate(s->output, (uint64_t)count + 1, 4, &ok);
    emitted->exits = ir_allocate(s->output, (uint64_t)s->exit_count + 1, 4, &ok);
    emitted->label_records = function->label_count != 0 ? ir_allocate(s->output, function->label_count, 4, &ok) : NULL;
    LinkReference* references = ir_allocate_written(s->output, (uint64_t)emitted->reference_count + 1, sizeof(LinkReference), &ok);
    uint32_t* map = ir_allocate(s->scratch, (uint64_t)old_count + 2, 4, &ok);
    uint32_t* block_new = ir_allocate(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    uint32_t* branch_new = ir_allocate(s->scratch, (uint64_t)s->buffer.branch_count + 1, 4, &ok);
    if (!ok)
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_MEMORY, BUSTER_IR_NONE);
    }
    if (s->error == TIER1_EMIT_OK)
    {
        if (tier1_frame_emit(frame, false, &final) != TIER1_FRAME_EMIT_OK)
        {
            BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_FRAME, BUSTER_IR_NONE);
        }
    }
    emitted->body_record = final.count;
    Tier1SweepCopy copy = { .final = &final, .frame = frame, .after = after, .before = before, .next = next, .map = map, .branch_new = branch_new, .slot_item = slot_item };
    // The entry's records, then the parameters' stores, then each block: the stores at its start, then its records.
    if (s->error == TIER1_EMIT_OK)
    {
        tier1_sweep_copy(s, &copy, 0, s->block_first[0], 0, 0, 0, 0);
        tier1_sweep_stores(s, &copy, at_entry);
    }
    for (uint32_t k = 0; s->error == TIER1_EMIT_OK && k < blocks; k += 1)
    {
        const uint32_t block = s->layout[k];
        block_new[block] = final.count;
        tier1_sweep_stores(s, &copy, at_block[block]);
        tier1_sweep_copy(s, &copy, s->block_first[block], s->block_end[block], s->block_branches[2 * block], s->block_branches[2 * block + 1], s->block_exits[2 * block], s->block_exits[2 * block + 1]);
    }
    if (s->error == TIER1_EMIT_OK)
    {
        map[old_count] = final.count;
        block_new[blocks] = final.count;
        for (uint32_t k = 0; k < s->pending; k += 1)
        {
            const uint32_t goal = s->pending_goals[k];
            const uint32_t slot = branch_new[s->pending_branches[k]];
            if (slot != UINT32_MAX)
            {
                final.targets[slot] = (goal & BUSTER_TIER1_EMIT_CFG_STUB) != 0 ? map[s->stub_first[goal & ~BUSTER_TIER1_EMIT_CFG_STUB]] : block_new[goal];
            }
        }
        // The references in the code's order, which the encoder's fixups follow: block by block.
        uint32_t placed = 0;
        for (uint32_t k = 0; k < blocks && references != NULL; k += 1)
        {
            const uint32_t block = s->layout[k];
            for (uint32_t r = s->block_references[2 * block]; r < s->block_references[2 * block + 1]; r += 1)
            {
                references[placed] = emitted->references[r];
                references[placed].instruction = map[references[placed].instruction];
                placed += 1;
            }
        }
        if (placed == emitted->reference_count)
        {
            emitted->references = references;
        }
        else
        {
            BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, BUSTER_IR_NONE);
        }
        for (uint32_t k = 0; k < function->label_count; k += 1)
        {
            const uint32_t goal = s->label_goals[k];
            const uint32_t held = function->labels[k];
            emitted->label_records[k] = s->label_owners[k] != 0 ? ((goal & BUSTER_TIER1_EMIT_CFG_STUB) != 0 ? map[s->stub_first[goal & ~BUSTER_TIER1_EMIT_CFG_STUB]] : block_new[goal]) :
                                        held < blocks ? block_new[held] : UINT32_MAX;
        }
        emitted->label_count = function->label_count;
        emitted->exit_count = s->exit_count;
        emitted->dispatch_after = emitted->dispatch_after != 0 && emitted->dispatch_after != UINT32_MAX ? map[emitted->dispatch_after - 1] + 1 : emitted->dispatch_after;
        emitted->frame_events = final.events;
        emitted->frame_event_count = final.event_count;
        emitted->spill_stores += stores;
        emitted->allocation.spill_count = colored_spills;
        code->records = final.records;
        code->count = final.count;
        code->branches = final.branches;
        code->targets = final.targets;
        code->branch_count = final.branch_count;
        code->error_node = BUSTER_IR_NONE;
        if (x86_validate(final.records, final.count) != final.count)
        {
            BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, BUSTER_IR_NONE);
        }
        for (uint32_t r = 0; s->error == TIER1_EMIT_OK && r < final.count; r += 1)
        {
            if (!x86_target_form_allowed(s->allowed, final.records[r].form))
            {
                BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_TARGET, BUSTER_IR_NONE);
            }
        }
    }
}

// Forward declaration for web construction after liveness.
static void tier1_sweep_webs(Tier1Sweep* s);

// A function by the sweeps: TIER1_EMIT_OK with `result` as the CFG consumer leaves it for the driver (the code, its
// references, labels, exits and frame events, the frame and the counts), or an error with `result` and both arenas as
// they were. TIER1_EMIT_UNSUPPORTED is a function outside the slice, `refusal` saying why: the caller's to compile by
// tier1_emit_function_cfg.
static __attribute__((unused)) Tier1EmitError tier1_sweep_function(const Tier1SelectPlan* plan, const IrCfg* cfg, const Tier1EmitOptions* options, const uint8_t* allowed_forms, Arena* output, Arena* scratch,
                                                                  Tier1EmitResult* result, uint32_t* error_node, uint32_t off, Tier1SweepOutcome* outcome)
{
    const uint64_t output_mark = output->length;
    const uint64_t scratch_mark = scratch->length;
    Tier1EmitResult emitted = { 0 };
    Tier1Sweep sweep = { .plan = plan, .function = plan->function, .cfg = cfg, .options = options, .allowed = allowed_forms, .output = output, .scratch = scratch, .emitted = &emitted, .error_node = BUSTER_IR_NONE };
    Tier1Sweep* s = &sweep;
    s->off = off;
    s->refusal = tier1_sweep_admit(plan, cfg, options, off, &s->error_node);
    s->error = s->refusal == TIER1_SWEEP_TAKEN ? TIER1_EMIT_OK : TIER1_EMIT_UNSUPPORTED;
    if (options->diagnostic != NULL)
    {
        *options->diagnostic = (Tier1EmitDiagnostic){ 0 };
    }
    if (s->error == TIER1_EMIT_OK)
    {
        const IrFunction* function = plan->function;
        const uint32_t count = function->instruction_count;
        const uint32_t blocks = function->block_count;
        const uint32_t uses = plan->effective_use_count;
        s->count = count;
        s->blocks = blocks;
        bool ok = true;
        // The frame's reservations, from the frame objects alone: the values' slots are 8 bytes and ask for nothing more.
        uint32_t calls = 0;
        uint32_t fixed = 0;
        uint32_t returns = 0;
        uint32_t phi_operand_total = 0;
        for (uint32_t node = 0; node < count; node += 1)
        {
            calls += plan->covered[node] == 0 && tier1_select_function_call(function, node) ? 1 : 0;
            fixed += plan->covered[node] == 0 && tier1_select_fixed_registers(plan->patterns[node].rule) != 0 ? 1 : 0;
            returns += function->op[node] == IR_RET ? 1 : 0;
            phi_operand_total += function->op[node] == IR_PHI ? function->b[node] : 0;
        }
        const uint32_t objects = function->slot_count;
        uint32_t* starts = ir_allocate(scratch, (uint64_t)objects + 1, 4, &ok);
        uint32_t* ends = ir_allocate(scratch, (uint64_t)objects + 1, 4, &ok);
        uint32_t* sizes = ir_allocate(scratch, (uint64_t)objects + 1, 4, &ok);
        uint32_t* alignments = ir_allocate(scratch, (uint64_t)objects + 1, 4, &ok);
        for (uint32_t o = 0; ok && o < objects; o += 1)
        {
            starts[o] = 0;
            ends[o] = 1;
            sizes[o] = function->slots[o].size != 0 ? (uint32_t)function->slots[o].size : 1;
            alignments[o] = function->slots[o].alignment != 0 ? function->slots[o].alignment : 1;
        }
        const AbiCall call_abi = { .stack_alignment_log2 = BUSTER_ABI_STACK_ALIGNMENT_LOG2 };
        const Tier1FrameRequest request = {
            .slots = { .start = starts, .end = ends, .size = sizes, .alignment = alignments, .count = objects, .column_count = objects },
            .calls = &call_abi,
            .call_count = calls != 0,
            .flags = tier1_emit_cfg_frame_flags(function, options, calls != 0),
        };
        Tier1FrameRequirements requirements = { 0 };
        const Tier1FrameError required = ok ? tier1_frame_requirements(&request, &requirements) : TIER1_FRAME_CAPACITY;
        if (required != TIER1_FRAME_OK || requirements.realigned || requirements.dynamic_stack)
        {
            s->refusal = TIER1_SWEEP_FRAME;
            s->error = TIER1_EMIT_UNSUPPORTED;
        }
        const uint32_t reserved = requirements.reserved_registers | (1u << BUSTER_TIER1_SELECT_SCRATCH) | (1u << X86_REGISTER_RSP);
        s->callee = BUSTER_TIER1_EMIT_CFG_CALLEE & ~reserved;
        s->allocatable = ((BUSTER_TIER1_SWEEP_CALLER & ~(uint64_t)reserved & options->register_mask) | s->callee) | BUSTER_TIER1_SWEEP_VECTORS;
        s->holes.vex = !x86_target_form_allowed(allowed_forms, X86_FORM_VMOVDQA64_X_XM128);
        s->holes.sse = !x86_target_form_allowed(allowed_forms, X86_FORM_VMOVDQU_X_XM128);
        s->holes.avx2 = x86_target_form_allowed(allowed_forms, X86_FORM_VPCMPEQD_Y_Y_YM256);
        s->holes.unsigned_dword_memory_forms = tier1_emit_unsigned_dword_memory_forms(allowed_forms);
        s->holes.unsigned_i64_float_forms = tier1_select_unsigned_qword_forms(allowed_forms);
        s->holes.opmask = !s->holes.vex ? 1 : 0;
        // The body's records, before the finish gives them their places.
        const uint64_t capacity = (uint64_t)count * BUSTER_TIER1_SELECT_RECORDS_PER_NODE + (uint64_t)calls * BUSTER_TIER1_EMIT_CALL_RECORDS + (uint64_t)fixed * BUSTER_TIER1_SELECT_FIXED_RECORDS +
                                  (uint64_t)uses * 5 + (uint64_t)count + (uint64_t)calls * BUSTER_TIER1_SWEEP_LOCATIONS +
                                  (uint64_t)(cfg->edge_count + 1) * (2 * BUSTER_TIER1_SWEEP_MOVES + BUSTER_TIER1_SWEEP_LOCATIONS + 4) * 2 + (uint64_t)blocks * 4 + 256;
        const uint64_t branch_capacity = (uint64_t)cfg->edge_count * 2 + (uint64_t)blocks * 2 + 16;
        ok = ok && capacity <= UINT32_MAX / 2;
        s->buffer.capacity = (uint32_t)capacity;
        s->buffer.branch_capacity = (uint32_t)branch_capacity;
        s->buffer.records = ir_allocate_written(scratch, capacity, sizeof(X86Instruction), &ok);
        s->buffer.branches = ir_allocate_written(scratch, branch_capacity, 4, &ok);
        s->buffer.targets = ir_allocate_written(scratch, branch_capacity, 4, &ok);
        s->pending_branches = ir_allocate_written(scratch, branch_capacity, 4, &ok);
        s->pending_goals = ir_allocate_written(scratch, branch_capacity, 4, &ok);
        s->stub_capacity = cfg->edge_count + 1;
        s->stub_first = ir_allocate_written(scratch, s->stub_capacity, 4, &ok);
        s->patch_capacity = (uint32_t)(capacity / 2);
        s->patches = ir_allocate_written(scratch, s->patch_capacity, sizeof(Tier1SweepPatch), &ok);
        s->registers = ir_allocate_written(scratch, (uint64_t)count + 1, 1, &ok);
        s->flags = ir_allocate(scratch, (uint64_t)count + 1, 1, &ok);
        s->def_register = ir_allocate(scratch, (uint64_t)count + 1, 1, &ok);
        s->slot_wide = ir_allocate(scratch, (uint64_t)count + 1, 1, &ok);
        s->encoding = s->holes.sse ? BUSTER_TIER1_ENCODING_SSE : s->holes.vex ? BUSTER_TIER1_ENCODING_VEX : BUSTER_TIER1_ENCODING_EVEX;
        s->next_use = ir_allocate(scratch, (uint64_t)count + 1, 4, &ok);
        s->def_next = ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok);
        s->home = ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok);
        s->anchor = ir_allocate(scratch, (uint64_t)count + 1, 4, &ok);
        s->use_next = ir_allocate_written(scratch, (uint64_t)uses + 1, 4, &ok);
        s->global_ids = ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok);
        s->global_values = ir_allocate(scratch, (uint64_t)count + 1, 4, &ok);
        s->has_phis = phi_operand_total != 0;
        const uint64_t first_cap = (uint64_t)uses + (uint64_t)phi_operand_total + 1;
        s->first_offsets = ir_allocate(scratch, 2 * (uint64_t)blocks + 2, 4, &ok);
        s->first_values = ir_allocate(scratch, first_cap, 4, &ok);
        s->first_positions = ir_allocate(scratch, first_cap, 4, &ok);
        s->first_counts = ir_allocate_written(scratch, first_cap, 2, &ok);
        s->first_crosses = ir_allocate_written(scratch, first_cap, 1, &ok);
        s->def_local_reads = ir_allocate(scratch, (uint64_t)count + 1, 2, &ok);
        s->def_local_crosses = ir_allocate(scratch, (uint64_t)count + 1, 1, &ok);
        s->block_peak = ir_allocate_written(scratch, 2 * (uint64_t)blocks + 2, 4, &ok);
        s->val_min_pos = ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok);
        s->val_max_pos = ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok);
        s->phi_web = s->has_phis ? ir_allocate(scratch, (uint64_t)count + 1, 4, &ok) : NULL;
        s->web_reg = s->has_phis ? ir_allocate_written(scratch, (uint64_t)count + 1, 1, &ok) : NULL;
        s->web_hint = s->has_phis ? ir_allocate_written(scratch, (uint64_t)count + 1, 1, &ok) : NULL;
        s->web_flags = s->has_phis ? ir_allocate(scratch, (uint64_t)count + 1, 1, &ok) : NULL;
        s->web_slot = s->has_phis ? ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok) : NULL;
        s->slot_value = ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok);
        s->slot_min_pos = ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok);
        s->slot_max_pos = ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok);
        s->slot_hotness = ir_allocate_written(scratch, (uint64_t)count + 1, sizeof(float), &ok);
        s->slot_referenced = ir_allocate_written(scratch, (uint64_t)count + 1, 1, &ok);
        s->val_lazy_count = ir_allocate(scratch, (uint64_t)count + 1, 1, &ok);
        s->val_lazy_freq = ir_allocate(scratch, (uint64_t)count + 1, sizeof(float), &ok);
        s->slot_next = ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok);
        s->slot_members = ir_allocate_written(scratch, (uint64_t)count + 1, 1, &ok);
        s->object_hotness = ir_allocate(scratch, (uint64_t)function->slot_count + 1, sizeof(float), &ok);
        s->loop_cand_stamp = ir_allocate(scratch, (uint64_t)count + 1, 4, &ok);
        s->loop_cand_idx = ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok);
        s->entry = ir_allocate_written(scratch, (uint64_t)blocks * BUSTER_TIER1_SWEEP_LOCATIONS, 4, &ok);
        s->entry_set = ir_allocate(scratch, (uint64_t)blocks + 1, 1, &ok);
        s->entry_held = ir_allocate(scratch, (uint64_t)blocks + 1, 8, &ok);
        s->block_first = ir_allocate(scratch, (uint64_t)blocks + 1, 4, &ok);
        s->block_calls = ir_allocate(scratch, (uint64_t)blocks + 1, 1, &ok);
        s->block_end = ir_allocate(scratch, (uint64_t)blocks + 1, 4, &ok);
        s->block_branches = ir_allocate(scratch, 2 * (uint64_t)blocks + 2, 4, &ok);
        s->block_exits = ir_allocate(scratch, 2 * (uint64_t)blocks + 2, 4, &ok);
        s->block_references = ir_allocate(scratch, 2 * (uint64_t)blocks + 2, 4, &ok);
        s->hint = ir_allocate_written(scratch, (uint64_t)count + 1, 1, &ok);
        s->hint_at = ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok);
        s->weight = ir_allocate(scratch, (uint64_t)count + 1, sizeof(float), &ok);
        s->call_weight = ir_allocate(scratch, (uint64_t)count + 1, sizeof(float), &ok);
        s->static_calls = ir_allocate(scratch, (uint64_t)count + 1, 2, &ok);
        s->static_reads = ir_allocate(scratch, (uint64_t)count + 1, 2, &ok);
        s->avoid_fixed = ir_allocate(scratch, (uint64_t)count + 1, 1, &ok);
        s->resident_reg = ir_allocate_written(scratch, (uint64_t)count + 1, 1, &ok);
        s->phi_of = ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok);
        s->phi_of_freq = ir_allocate_written(scratch, (uint64_t)count + 1, sizeof(float), &ok);
        s->phi_register = ir_allocate_written(scratch, (uint64_t)count + 1, 1, &ok);
        s->label_goals = ir_allocate(scratch, (uint64_t)function->label_count + 1, 4, &ok);
        s->label_owners = ir_allocate(scratch, (uint64_t)function->label_count + 1, 1, &ok);
        s->exit_capacity = returns + 1;
        s->exits = ir_allocate_written(scratch, s->exit_capacity, 4, &ok);
        // In the sweep's order here; the finish writes them in the code's order, in `output`.
        const uint64_t reference_capacity = (uint64_t)count + 2 * (uint64_t)uses + 4 * (uint64_t)cfg->edge_count + 16;
        ok = ok && reference_capacity <= UINT32_MAX;
        emitted.reference_capacity = (uint32_t)reference_capacity;
        emitted.references = ir_allocate_written(scratch, reference_capacity, sizeof(LinkReference), &ok);
        if (!ok && s->error == TIER1_EMIT_OK)
        {
            s->refusal = TIER1_SWEEP_SIZE;
            s->error = TIER1_EMIT_UNSUPPORTED;
        }
        if (s->error == TIER1_EMIT_OK)
        {
            memset(s->registers, 0xff, (uint64_t)count + 1);
            memset(s->hint, 0xff, (uint64_t)count + 1);
            memset(s->hint_at, 0xff, ((uint64_t)count + 1) * 4);
            memset(s->resident_reg, 0xff, (uint64_t)count + 1);
            memset(s->phi_of, 0xff, ((uint64_t)count + 1) * 4);
            memset(s->phi_register, 0xff, (uint64_t)count + 1);
            if (s->has_phis)
            {
                memset(s->web_reg, 0xff, (uint64_t)count + 1);
                memset(s->web_hint, 0xff, (uint64_t)count + 1);
                memset(s->web_slot, 0xff, ((uint64_t)count + 1) * 4);
            }
            memset(s->def_next, 0xff, ((uint64_t)count + 1) * 4);
            memset(s->home, 0xff, ((uint64_t)count + 1) * 4);
            memset(s->slot_next, 0xff, ((uint64_t)count + 1) * 4);
            memset(s->use_next, 0xff, ((uint64_t)uses + 1) * 4);
            for (uint32_t node = 0; node < count; node += 1)
            {
                const uint32_t rule = plan->covered[node] ? TIER1_RULE_NONE : plan->patterns[node].rule;
                const bool value = plan->covered[node] == 0 && function->type[node] != IR_VOID;
                const bool leaf = value && rule != TIER1_RULE_NONE && tier1_sweep_recomputable(plan, node);
                const bool vector = value && function->type[node] == IR_V4I32;
                s->wide |= vector;
                s->flags[node] = (uint8_t)((value ? BUSTER_TIER1_SWEEP_VALUE : 0) | (value && (vector || tier1_select_float_width(function->type[node]) != 0) ? BUSTER_TIER1_SWEEP_FLOAT : 0) |
                                           (value && leaf && options->rematerialize ? BUSTER_TIER1_SWEEP_RECOMPUTED : 0));
                if (plan->covered[node] == 0 && tier1_select_function_call(function, node))
                {
                    s->block_calls[cfg->instruction_blocks[node]] = 1;
                }
            }
            if (!tier1_sweep_order(s) || !tier1_sweep_layout(s))
            {
                s->refusal = TIER1_SWEEP_SIZE;
                s->error = TIER1_EMIT_UNSUPPORTED;
            }
            if (s->error == TIER1_EMIT_OK && s->has_loops)
            {
                tier1_sweep_mark_resident(s);
            }
            if (s->error == TIER1_EMIT_OK && (!tier1_sweep_liveness(s) || !tier1_sweep_loops(s)))
            {
                s->refusal = TIER1_SWEEP_SIZE;
                s->error = TIER1_EMIT_UNSUPPORTED;
            }
            if (s->error == TIER1_EMIT_OK && s->has_phis)
            {
                tier1_sweep_webs(s);
            }
        }
        if (s->error == TIER1_EMIT_OK)
        {
            s->node_pos = 0u;
            tier1_sweep_parameters(s);
        }
        for (uint32_t k = s->ordered; s->error == TIER1_EMIT_OK && k < blocks; k += 1)
        {
            tier1_sweep_block(s, s->order[k]);
        }
        for (uint32_t block = 0; s->error == TIER1_EMIT_OK && block < blocks; block += 1)
        {
            if (s->visited[block] == 0)
            {
                tier1_sweep_block(s, block);
            }
        }
        if (s->error == TIER1_EMIT_OK)
        {
            tier1_sweep_finish(s);
        }
        if (s->error == TIER1_EMIT_OK)
        {
            tier1_emit_vex(plan, allowed_forms, &emitted.code);
        }
    }
    arena_pop_to(scratch, scratch_mark);
    if (s->error == TIER1_EMIT_OK)
    {
        emitted.retained_bytes = output->length - output_mark;
        *result = emitted;
    }
    else
    {
        arena_pop_to(output, output_mark);
    }
    if (error_node != NULL)
    {
        *error_node = s->error_node;
    }
    *outcome = (Tier1SweepOutcome){ .refusal = s->refusal, .line = s->error_line };
    return s->error;
}

