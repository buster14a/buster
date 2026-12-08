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
// predecessors, source rows (-g) and the certificates (--verify). The 16-byte vectors an aggregate's copy loads and
// stores are written (16-byte slots, the vector class's forms at the target's encoding) and taken on request alone
// (BUSTER_TIER1_SWEEP_WITH_VECTORS): with them the sweeps take sqlite3VdbeExec, whose code is then slower than the
// CFG consumer's. Every pass here is ordered: #4336 has the argument.

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define BUSTER_TIER1_SWEEP_NONE UINT32_MAX
// A next use past the block for a value that is live out of it, and none.
#define BUSTER_TIER1_SWEEP_FAR 0x7fffffffu
#define BUSTER_TIER1_SWEEP_DEAD UINT32_MAX
// Register locations are tier1_cfg.c's: a general register's number, an xmm register's 32 + n.
#define BUSTER_TIER1_SWEEP_LOCATIONS 48u
#define BUSTER_TIER1_SWEEP_GENERAL 0u
#define BUSTER_TIER1_SWEEP_VECTOR 1u
#define BUSTER_TIER1_SWEEP_CALLER UINT64_C(0x7c7)
#define BUSTER_TIER1_SWEEP_VECTORS (UINT64_C(0x7fff) << 32)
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
#define BUSTER_TIER1_SWEEP_LOOP_DEPTH 20u
// The weight past which a value that lives across calls is worth a callee-saved register the frame doesn't save yet
// (its push and its pop, once a call of the function), and how many times a holder's weight a value's must be to take
// its callee-saved register from it.
#define BUSTER_TIER1_SWEEP_SAVE_WEIGHT 2.0f
#define BUSTER_TIER1_SWEEP_STEAL_WEIGHT 2.0f
// --tier1-sweeps=back:FIRST-LAST:MASK's parts (a prototype's aid, to find the part behind a difference). Turned off
// by their bits: a definition's taking of a lighter holder's callee-saved register, the loop rule, the weights (a
// value that lives across a call then asks for a callee-saved register whatever it weighs), the stores where a value
// is first put out (each is then stored after its definition), and a definition into the register its phi has. Turned
// on by its bit: the 16-byte vectors of aggregates' copies, whose functions are refused without it: with them the
// sweeps take sqlite3VdbeExec, whose code then runs 14% more instructions than the CFG consumer's (#4410).
#define BUSTER_TIER1_SWEEP_OFF_STEAL 0x01u
#define BUSTER_TIER1_SWEEP_OFF_LOOP_RULE 0x02u
#define BUSTER_TIER1_SWEEP_OFF_WEIGHTS 0x04u
#define BUSTER_TIER1_SWEEP_OFF_LAZY_STORES 0x08u
#define BUSTER_TIER1_SWEEP_OFF_PHI_HINTS 0x10u
#define BUSTER_TIER1_SWEEP_WITH_VECTORS 0x20u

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
    // By node: its uses' blocks' frequencies summed, the measure of what its register is worth.
    float* weight;
    // By node: a phi that reads it along an edge out of a block (the last the backward pass saw), and by phi the
    // register its block's entry state gives it, UINT8_MAX in its slot or before the state is set: a value is defined
    // into its phi's register where that is free.
    uint32_t* phi_of;
    uint8_t* phi_register;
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
    // Each block's estimated frequency, with the entry's 1: the flow that reaches it along the order's forward edges, a
    // block's split evenly among them, times 2^BUSTER_TIER1_SWEEP_LOOP_TURNS_SHIFT for each loop around it. The loops are the
    // order's: a retreating edge's target is a header, and its loop the order's interval to its last latch.
    double* frequency;
    // By block: whether it has a call (the backward pass's), and whether it is the header of a loop that calls on most
    // of its turns: the calling blocks of its interval run, by the estimate, at least half as often as it does.
    uint8_t* block_calls;
    uint8_t* loop_calls;
    // The sweep's order of the blocks from place `ordered` on (tier1_sweep_order), the blocks it reaches, and by header
    // its loop's last place plus one.
    uint32_t* order;
    uint32_t ordered;
    uint8_t* visited;
    uint32_t* loop_end;
    // Each block's values live into it that it reads, with their first uses there.
    uint32_t* first_offsets;
    uint32_t* first_values;
    uint32_t* first_positions;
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
    uint32_t used_callee;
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

// The last record's frame place, to patch in the finish.
static void tier1_sweep_patch(Tier1Sweep* s, uint32_t record, uint32_t kind, uint32_t index)
{
    if (s->patch_count < s->patch_capacity)
    {
        s->patches[s->patch_count] = (Tier1SweepPatch){ .record = record, .kind = kind, .index = index };
        s->patch_count += 1;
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
        // A 16-byte vector where it is an aggregate's copy alone (loaded, joined by a phi, and stored), where the mask
        // asks for them (BUSTER_TIER1_SWEEP_WITH_VECTORS).
        const bool scalar = type == IR_VOID || type == IR_I1 || type == IR_I8 || type == IR_I16 || type == IR_I32 || type == IR_I64 || type == IR_PTR || type == IR_F32 || type == IR_F64;
        bool typed = scalar || (type == IR_V4I32 && (op == IR_LOAD || op == IR_PHI) && (off & BUSTER_TIER1_SWEEP_WITH_VECTORS) != 0);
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
                    if (value < count && plan->covered[value] == 0 && instruction_blocks[value] != from && (s->flags[value] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0)
                    {
                        s->global_ids[value] = 0;
                    }
                }
            }
            for (uint32_t u = plan->effective_use_offsets[node]; u < plan->effective_use_offsets[node + 1]; u += 1)
            {
                const uint32_t value = plan->effective_use_values[u];
                if (value < count && instruction_blocks[value] != block && (s->flags[value] & BUSTER_TIER1_SWEEP_RECOMPUTED) == 0)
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
// loop that starts inside another makes it reach as far (`loop_end`, by header: its last place plus one). A block's
// frequency is Tier1Sweep.frequency's.
static bool tier1_sweep_order(Tier1Sweep* s)
{
    const IrCfg* cfg = s->cfg;
    const uint32_t blocks = s->blocks;
    bool ok = true;
    s->order = ir_allocate(s->scratch, (uint64_t)blocks + 1, 4, &ok);
    s->visited = ir_allocate(s->scratch, (uint64_t)blocks + 1, 1, &ok);
    s->frequency = ir_allocate(s->scratch, (uint64_t)blocks + 1, sizeof(double), &ok);
    s->loop_end = ir_allocate(s->scratch, (uint64_t)blocks + 1, 4, &ok);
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
            // Its successors but the next block, then the next block where it is one.
            uint32_t next = BUSTER_TIER1_SWEEP_NONE;
            while (next == BUSTER_TIER1_SWEEP_NONE && cursors[block] <= edges)
            {
                const uint32_t k = cursors[block];
                cursors[block] += 1;
                uint32_t candidate = BUSTER_TIER1_SWEEP_NONE;
                if (k < edges)
                {
                    candidate = cfg->successors[e_first + k] != block + 1 ? cfg->successors[e_first + k] : BUSTER_TIER1_SWEEP_NONE;
                }
                else
                {
                    for (uint32_t e = 0; e < edges; e += 1)
                    {
                        candidate = cfg->successors[e_first + e] == block + 1 ? block + 1 : candidate;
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
        // Each block's place, the flow along the forward edges, and each header's last latch (`last`, plus one).
        uint32_t* places = cursors;
        for (uint32_t k = ordered; k < blocks; k += 1)
        {
            places[order[k]] = k;
        }
        s->frequency[0] = 1.0;
        for (uint32_t k = ordered; k < blocks; k += 1)
        {
            const uint32_t e_first = cfg->successor_offsets[order[k]];
            const uint32_t e_end = cfg->successor_offsets[order[k] + 1];
            uint32_t forward = 0;
            for (uint32_t e = e_first; e < e_end; e += 1)
            {
                const uint32_t place = places[cfg->successors[e]];
                last[place] = place <= k && k + 1 > last[place] ? k + 1 : last[place];
                forward += place > k ? 1 : 0;
            }
            const double share = forward != 0 ? s->frequency[order[k]] / (double)forward : 0.0;
            for (uint32_t e = e_first; e < e_end; e += 1)
            {
                s->frequency[cfg->successors[e]] += places[cfg->successors[e]] > k ? share : 0.0;
            }
        }
        // The loops open at each place: `stack` has their ends and `opened` their headers' places.
        uint32_t open = 0;
        for (uint32_t k = ordered; k <= blocks; k += 1)
        {
            while (open != 0 && (k == blocks || stack[open - 1] < k))
            {
                s->loop_end[order[opened[open - 1]]] = stack[open - 1] + 1;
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
                s->frequency[order[k]] *= (double)(UINT64_C(1) << (BUSTER_TIER1_SWEEP_LOOP_TURNS_SHIFT * depth_here));
            }
        }
    }
    s->ordered = ordered;
    return ok;
}

// The loops that call on most of their turns (Tier1Sweep.loop_calls), once the backward pass knows the blocks with
// calls: `calling[k]` is the frequency of those before place k.
static bool tier1_sweep_loops(Tier1Sweep* s)
{
    const uint32_t blocks = s->blocks;
    bool ok = true;
    s->loop_calls = ir_allocate(s->scratch, (uint64_t)blocks + 1, 1, &ok);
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
    return ok;
}

// The backward scans: see the header. `seen` (live below the scan's place), `first_calls` (the calls below a value's
// last use) and `read` (read in this block) are by node; `touched` are the values live into the block that it reads.
static bool tier1_sweep_liveness(Tier1Sweep* s)
{
    const IrFunction* function = s->function;
    const Tier1SelectPlan* plan = s->plan;
    const IrCfg* cfg = s->cfg;
    const uint32_t count = s->count;
    const uint32_t blocks = s->blocks;
    bool ok = tier1_sweep_global_liveness(s);
    const uint32_t words = s->words;
    uint32_t* seen = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
    uint32_t* first_calls = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
    uint32_t* read = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
    uint32_t* touched = ir_allocate(s->scratch, (uint64_t)count + 1, 4, &ok);
    uint32_t listed = 0;
    for (uint32_t block = 0; ok && block < blocks; block += 1)
    {
        const uint32_t stamp = block + 1;
        const uint32_t first = function->block_offsets[block];
        const uint32_t end = function->block_offsets[block + 1];
        uint32_t calls_below = 0;
        uint32_t touched_count = 0;
        memset(s->live, 0, ((uint64_t)words + 1) * 8);
        for (uint32_t e = cfg->successor_offsets[block]; e < cfg->successor_offsets[block + 1]; e += 1)
        {
            const uint32_t successor = cfg->successors[e];
            const uint64_t* row = &s->live_in[(uint64_t)successor * words];
            for (uint32_t w = 0; w < words; w += 1)
            {
                s->live[w] |= row[w];
            }
        }
        for (uint32_t w = 0; w < words; w += 1)
        {
            for (uint64_t left = s->live[w]; left != 0; left &= left - 1)
            {
                const uint32_t value = s->global_values[w * 64 + (uint32_t)__builtin_ctzll(left)];
                seen[value] = stamp;
                first_calls[value] = 0;
                s->next_use[value] = BUSTER_TIER1_SWEEP_FAR;
            }
        }
        // A successor's phi reads its operand at this block's end.
        for (uint32_t e = cfg->successor_offsets[block]; e < cfg->successor_offsets[block + 1]; e += 1)
        {
            const uint32_t successor = cfg->successors[e];
            for (uint32_t phi = function->block_offsets[successor]; phi < function->block_offsets[successor + 1] && function->op[phi] == IR_PHI; phi += 1)
            {
                const uint32_t value = plan->covered[phi] == 0 ? tier1_sweep_phi_operand(s->plan, phi, block) : BUSTER_IR_NONE;
                if (value < count)
                {
                    if (seen[value] != stamp)
                    {
                        seen[value] = stamp;
                        first_calls[value] = 0;
                    }
                    s->weight[value] += (float)s->frequency[block];
                    s->phi_of[value] = phi;
                    s->next_use[value] = end;
                }
            }
        }
        for (uint32_t k = end; k > first; k -= 1)
        {
            const uint32_t node = k - 1;
            if (plan->covered[node] == 0)
            {
                const Tier1SelectPattern* pattern = &plan->patterns[node];
                const bool calls = tier1_select_function_call(function, node);
                const uint32_t use_first = plan->effective_use_offsets[node];
                // The register this node's own first use wants it in, which its dying first operand may take in its turn.
                uint32_t wanted = UINT8_MAX;
                if ((s->flags[node] & BUSTER_TIER1_SWEEP_VALUE) != 0)
                {
                    const bool live = seen[node] == stamp;
                    s->def_next[node] = live ? s->next_use[node] : BUSTER_TIER1_SWEEP_DEAD;
                    s->flags[node] |= live && calls_below > first_calls[node] ? BUSTER_TIER1_SWEEP_CROSSES : 0;
                    wanted = live && s->hint_at[node] == s->def_next[node] && !calls && function->op[node] != IR_PHI ? s->hint[node] : UINT8_MAX;
                }
                // A call's arguments' registers, and a return's.
                uint8_t places[BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 2];
                const uint32_t use_count = plan->effective_use_offsets[node + 1] - use_first;
                const bool placed = calls && use_count <= BUSTER_TIER1_SELECT_MAX_ARGUMENTS + 2;
                if (placed)
                {
                    const IrCall* call = &function->calls[function->b[node]];
                    Tier1SelectPlaces taken = { 0 };
                    for (uint32_t a = 0; a < use_count; a += 1)
                    {
                        const Tier1SelectPlace place = a < call->argument_count ? tier1_select_argument_place(function, call, a, &taken) : (Tier1SelectPlace){ .kind = BUSTER_TIER1_PLACE_STACK };
                        places[a] = place.kind == BUSTER_TIER1_PLACE_GENERAL && place.index < BUSTER_ABI_INTEGER_ARGUMENTS ? tier1_select_parameter_registers[place.index] :
                                    place.kind == BUSTER_TIER1_PLACE_VECTOR ? (uint8_t)(32 + place.index) : UINT8_MAX;
                    }
                }
                const uint32_t returned = pattern->rule == TIER1_RULE_RETURN ? X86_REGISTER_RAX : pattern->rule == TIER1_RULE_FLOAT_RETURN ? 32u : UINT8_MAX;
                calls_below += calls ? 1 : 0;
                for (uint32_t u = plan->effective_use_offsets[node + 1]; u > use_first; u -= 1)
                {
                    const uint32_t value = plan->effective_use_values[u - 1];
                    if (value < count)
                    {
                        const bool live = seen[value] == stamp;
                        s->weight[value] += (float)s->frequency[block];
                        s->use_next[u - 1] = live ? s->next_use[value] : BUSTER_TIER1_SWEEP_DEAD;
                        const bool same_class = ((s->flags[value] ^ s->flags[node]) & BUSTER_TIER1_SWEEP_FLOAT) == 0;
                        const uint32_t hinted = placed ? places[u - 1 - use_first] : returned != UINT8_MAX && value == pattern->values[0] ? returned :
                                                !live && value == pattern->values[0] && same_class ? wanted : UINT8_MAX;
                        if (hinted != UINT8_MAX)
                        {
                            s->hint[value] = (uint8_t)hinted;
                            s->hint_at[value] = node;
                        }
                        if (!live)
                        {
                            seen[value] = stamp;
                            first_calls[value] = calls_below;
                        }
                        if (read[value] != stamp)
                        {
                            read[value] = stamp;
                            if (cfg->instruction_blocks[value] != block)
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
        s->first_offsets[block] = listed;
        for (uint32_t t = 0; t < touched_count; t += 1)
        {
            const uint32_t value = touched[t];
            s->first_values[listed] = value;
            s->first_positions[listed] = s->next_use[value];
            listed += 1;
            s->flags[value] |= calls_below > first_calls[value] ? BUSTER_TIER1_SWEEP_CROSSES : 0;
        }
        // A value that is live through a block with a call crosses it.
        const uint64_t* own = &s->live_in[(uint64_t)block * words];
        for (uint32_t w = 0; calls_below != 0 && w < words; w += 1)
        {
            for (uint64_t left = s->live[w] & own[w]; left != 0; left &= left - 1)
            {
                s->flags[s->global_values[w * 64 + (uint32_t)__builtin_ctzll(left)]] |= BUSTER_TIER1_SWEEP_CROSSES;
            }
        }
    }
    if (ok)
    {
        s->first_offsets[blocks] = listed;
    }
    return ok;
}

static void tier1_sweep_memory(Tier1Sweep* s, uint32_t class, uint32_t location, bool load, uint32_t kind, uint32_t index);

// A slot for the value, where it has none.
static void tier1_sweep_home(Tier1Sweep* s, uint32_t value)
{
    if ((s->flags[value] & (BUSTER_TIER1_SWEEP_RECOMPUTED | BUSTER_TIER1_SWEEP_SPILLED)) == 0)
    {
        s->flags[value] |= BUSTER_TIER1_SWEEP_SPILLED;
        s->home[value] = s->slot_count;
        s->slot_wide[s->slot_count] = s->function->type[value] == IR_V4I32;
        s->slot_count += 1;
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
// path has stored. Any other is stored here, where it is first put out: a path that never puts it out pays nothing, as
// a loop of handlers that each read a value and few call with it live (Lua's dispatch) does not. But a value put out
// where the code runs more often than its definition does (a loop the definition is outside of) would be stored on
// every turn, so it is stored once, right after its definition, and its slot holds it everywhere from then on.
static void tier1_sweep_save(Tier1Sweep* s, uint32_t value)
{
    if (!tier1_sweep_saved(s, value))
    {
        const uint32_t location = s->registers[value];
        const uint32_t id = s->global_ids[value];
        const bool hotter = s->frequency[s->block] > s->frequency[s->cfg->instruction_blocks[value]] || (s->off & BUSTER_TIER1_SWEEP_OFF_LAZY_STORES) != 0;
        if (hotter || location == UINT8_MAX)
        {
            tier1_sweep_always(s, value, BUSTER_TIER1_SWEEP_AT_DEFINITION);
        }
        else
        {
            tier1_sweep_home(s, value);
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

// Whether a value asks for a callee-saved register: one that lives across a call, where the frame already saves a
// free one outside `pinned`, or where its uses weigh more than a register's save and restore.
static bool tier1_sweep_keeps(const Tier1Sweep* s, uint32_t value, uint64_t pinned)
{
    const bool crosses = (s->flags[value] & (BUSTER_TIER1_SWEEP_CROSSES | BUSTER_TIER1_SWEEP_RECOMPUTED)) == BUSTER_TIER1_SWEEP_CROSSES;
    const bool paid = (s->callee & s->used_callee & ~s->held & ~pinned) != 0;
    return crosses && (paid || s->weight[value] > BUSTER_TIER1_SWEEP_SAVE_WEIGHT || (s->off & BUSTER_TIER1_SWEEP_OFF_WEIGHTS) != 0);
}

// A register of `class` outside `pinned` for a value: `wanted` where it is free, else a free one of the kind it asks for
// (callee-saved where its range crosses a call), else any free one, else the one whose holder's next use is farthest, a holder that costs no store
// first among equals. BUSTER_TIER1_SWEEP_NONE where every one is pinned.
static uint32_t tier1_sweep_choose(Tier1Sweep* s, uint32_t class, uint64_t pinned, bool crosses, uint32_t wanted)
{
    const uint64_t candidates = s->allocatable & tier1_sweep_class_mask(class) & ~pinned;
    const uint64_t free = candidates & ~s->held;
    uint32_t victim = BUSTER_TIER1_SWEEP_NONE;
    uint64_t victim_key = 0;
    for (uint64_t left = free == 0 ? candidates : 0; left != 0; left &= left - 1)
    {
        const uint32_t location = (uint32_t)__builtin_ctzll(left);
        const uint32_t value = s->owner[location];
        const uint64_t key = (uint64_t)s->next_use[value] << 1 | (tier1_sweep_saved(s, value) ? 1u : 0u);
        if (victim == BUSTER_TIER1_SWEEP_NONE || key > victim_key)
        {
            victim = location;
            victim_key = key;
        }
    }
    const uint64_t preferred = crosses ? free & s->callee : free & ~s->callee;
    const bool granted = wanted < BUSTER_TIER1_SWEEP_LOCATIONS && (free >> wanted & 1) != 0;
    uint32_t chosen = granted ? wanted : preferred != 0 ? (uint32_t)__builtin_ctzll(preferred) : free != 0 ? (uint32_t)__builtin_ctzll(free) : victim;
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

// The first `count` of a node's records into the buffer, with its reference, its frame object's patches and its
// immediate's request.
static void tier1_sweep_write(Tier1Sweep* s, const Tier1SelectRecords* records, uint32_t count, const LinkReference* reference, bool referenced, uint32_t object)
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
        if (object != BUSTER_IR_NONE && based)
        {
            tier1_sweep_patch(s, first + r, BUSTER_TIER1_SWEEP_PATCH_OBJECT, object);
        }
    }
    if (s->error == TIER1_EMIT_OK && records->requested && records->request < count)
    {
        tier1_select_requests_add(&s->requests, records, first, s->buffer.records);
    }
}

static void tier1_sweep_node_records(Tier1Sweep* s, uint32_t node)
{
    LinkReference reference = { 0 };
    bool referenced = false;
    uint32_t object = BUSTER_IR_NONE;
    const Tier1SelectRecords records = tier1_sweep_expand(s, node, &reference, &referenced, &object);
    tier1_sweep_write(s, &records, records.count, &reference, referenced, object);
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
        const bool crosses = (s->flags[value] & (BUSTER_TIER1_SWEEP_CROSSES | BUSTER_TIER1_SWEEP_RECOMPUTED)) == BUSTER_TIER1_SWEEP_CROSSES &&
                             ((s->callee & s->used_callee & ~s->held & ~pinned) != 0 || (s->off & BUSTER_TIER1_SWEEP_OFF_WEIGHTS) != 0);
        location = tier1_sweep_choose(s, (s->flags[value] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL, pinned, crosses, wanted);
        tier1_sweep_load(s, value, location);
        tier1_sweep_hold(s, location, value);
    }
    return location;
}

// Node `node`'s operands into registers, pinned together. Returns their locations' mask.
static uint64_t tier1_sweep_operands(Tier1Sweep* s, uint32_t node)
{
    const Tier1SelectPlan* plan = s->plan;
    const uint32_t first = plan->effective_use_offsets[node];
    const uint32_t end = plan->effective_use_offsets[node + 1];
    uint64_t pinned = 0;
    for (uint32_t u = first; u < end; u += 1)
    {
        const uint32_t value = plan->effective_use_values[u];
        pinned |= value < s->count && s->registers[value] != UINT8_MAX ? UINT64_C(1) << s->registers[value] : 0;
    }
    for (uint32_t u = first; u < end; u += 1)
    {
        const uint32_t value = plan->effective_use_values[u];
        if (value < s->count)
        {
            pinned |= UINT64_C(1) << tier1_sweep_ensure(s, value, pinned, BUSTER_TIER1_SWEEP_NONE);
        }
    }
    return pinned;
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

// The register node `node`'s result takes, its dead operands' registers free already (tier1_sweep_advance): `preferred`
// where it is free and of its class, else tier1_sweep_choose's outside `pinned`, the live operands', and `avoided`.
// Its first use's register (its hint) comes before `preferred` where that use is the next thing to read it. A value
// that asks for a callee-saved register where none is free may take a lighter holder's (tier1_sweep_steal).
static uint32_t tier1_sweep_destination(Tier1Sweep* s, uint32_t node, uint32_t preferred, uint64_t pinned, uint64_t avoided)
{
    const uint32_t class = (s->flags[node] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL;
    const bool crosses = tier1_sweep_keeps(s, node, 0);
    const uint64_t usable = s->allocatable & tier1_sweep_class_mask(class) & ~avoided;
    const uint32_t hint = s->hint_at[node] == s->def_next[node] && s->def_next[node] != BUSTER_TIER1_SWEEP_DEAD ? s->hint[node] : UINT8_MAX;
    const bool hinted = hint < BUSTER_TIER1_SWEEP_LOCATIONS && s->owner[hint] == BUSTER_TIER1_SWEEP_NONE && (usable >> hint & 1) != 0;
    // The register of the phi that reads it along an edge, where its block's entry state has given it one.
    const uint32_t joined = s->phi_of[node] != BUSTER_TIER1_SWEEP_NONE && (s->off & BUSTER_TIER1_SWEEP_OFF_PHI_HINTS) == 0 ? s->phi_register[s->phi_of[node]] : UINT8_MAX;
    const bool joins = !hinted && joined < BUSTER_TIER1_SWEEP_LOCATIONS && s->owner[joined] == BUSTER_TIER1_SWEEP_NONE && (usable >> joined & 1) != 0;
    preferred = hinted ? hint : joins ? joined : preferred;
    const bool fits = preferred < BUSTER_TIER1_SWEEP_LOCATIONS && s->owner[preferred] == BUSTER_TIER1_SWEEP_NONE && (usable >> preferred & 1) != 0 &&
                      (hinted || joins || !crosses || (s->callee >> preferred & 1) != 0 || (s->callee & s->allocatable) == 0);
    const uint64_t live = pinned & s->held;
    const bool taken = !fits && crosses && class == BUSTER_TIER1_SWEEP_GENERAL && (s->callee & usable & ~s->held & ~live) == 0 && (s->off & BUSTER_TIER1_SWEEP_OFF_STEAL) == 0;
    const uint32_t stolen = taken ? tier1_sweep_steal(s, node, live | avoided, pinned) : BUSTER_TIER1_SWEEP_NONE;
    return fits ? preferred : stolen != BUSTER_TIER1_SWEEP_NONE ? stolen : tier1_sweep_choose(s, class, live | avoided, crosses, BUSTER_TIER1_SWEEP_NONE);
}

// An ordinary node: its operands, its result's register and its records.
static void tier1_sweep_node(Tier1Sweep* s, uint32_t node)
{
    const Tier1SelectPattern* pattern = &s->plan->patterns[node];
    const bool value = (s->flags[node] & BUSTER_TIER1_SWEEP_VALUE) != 0;
    const uint64_t pinned = tier1_sweep_operands(s, node);
    tier1_sweep_advance(s, node);
    uint32_t destination = BUSTER_TIER1_SWEEP_NONE;
    if (value)
    {
        const uint32_t left = pattern->values[0];
        const uint32_t preferred = left < s->count && s->next_use[left] == BUSTER_TIER1_SWEEP_DEAD ? s->registers[left] : BUSTER_TIER1_SWEEP_NONE;
        destination = tier1_sweep_destination(s, node, preferred, pinned, 0);
        s->registers[node] = (uint8_t)destination;
    }
    tier1_sweep_node_records(s, node);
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
    const uint64_t pinned = tier1_sweep_operands(s, node);
    tier1_sweep_advance(s, node);
    // The holders of the fixed registers that live past the node: saved now, and out of them after it.
    uint32_t leaving = 0;
    uint32_t holders[16];
    for (uint32_t left = fixed; left != 0; left &= left - 1)
    {
        const uint32_t location = (uint32_t)__builtin_ctz(left);
        const uint32_t holder = s->owner[location];
        const bool kept = holder != BUSTER_TIER1_SWEEP_NONE && holder == reader && location == X86_REGISTER_RCX;
        if (holder != BUSTER_TIER1_SWEEP_NONE && !kept)
        {
            tier1_sweep_save(s, holder);
            s->owner[location] = BUSTER_TIER1_SWEEP_NONE;
            s->held &= ~(UINT64_C(1) << location);
            holders[location] = holder;
            leaving |= 1u << location;
        }
    }
    const bool divides = pattern->rule == TIER1_RULE_DIVIDE;
    const uint32_t natural = divides ? ((pattern->immediate & 2) != 0 ? X86_REGISTER_RDX : X86_REGISTER_RAX) : BUSTER_TIER1_SWEEP_NONE;
    const uint32_t left_value = pattern->values[0];
    const uint32_t reused = left_value < s->count && s->next_use[left_value] == BUSTER_TIER1_SWEEP_DEAD && s->registers[left_value] != X86_REGISTER_RCX ? s->registers[left_value] : BUSTER_TIER1_SWEEP_NONE;
    // A shift's result stays out of rcx, which its count takes.
    const uint64_t avoided = pattern->rule == TIER1_RULE_SHIFT ? UINT64_C(1) << X86_REGISTER_RCX : 0;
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
            const Tier1SelectPlace place = { .kind = a < arguments ? kinds[a] : BUSTER_TIER1_PLACE_GENERAL, .index = indices[a] };
            const uint32_t wanted = a >= arguments ? BUSTER_TIER1_SWEEP_NONE : place.kind == BUSTER_TIER1_PLACE_VECTOR ? 32u + place.index :
                                    place.index < BUSTER_ABI_INTEGER_ARGUMENTS ? tier1_select_parameter_registers[place.index] : BUSTER_TIER1_SWEEP_NONE;
            const uint32_t location = tier1_sweep_ensure(s, plan->effective_use_values[first + a], pinned, wanted);
            pinned |= UINT64_C(1) << location;
            argument_registers[a] = location;
        }
    }
    tier1_sweep_advance(s, node);
    // Every other holder of a register the call clobbers lives past it: into its slot, and out of the register.
    for (uint64_t left = s->held & ~(uint64_t)BUSTER_TIER1_EMIT_CFG_CALLEE; left != 0; left &= left - 1)
    {
        tier1_sweep_evict(s, (uint32_t)__builtin_ctzll(left));
    }
    tier1_sweep_retire(s, node);
    const bool value = (s->flags[node] & BUSTER_TIER1_SWEEP_VALUE) != 0;
    const bool floating = (s->flags[node] & BUSTER_TIER1_SWEEP_FLOAT) != 0;
    uint32_t destination = floating ? 32 : X86_REGISTER_RAX;
    if (value && !floating && tier1_sweep_keeps(s, node, 0))
    {
        const uint64_t free = s->callee & s->allocatable & ~s->held;
        destination = free != 0 ? (uint32_t)__builtin_ctzll(free) : destination;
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
    if (location != UINT8_MAX)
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

// A block's entry state from the state its first emitted predecessor ends with: the holders live into it, then its
// phis, each in the register its operand leaves, else a free one, else one a value live into the block gives up, else
// in its slot.
static void tier1_sweep_enter(Tier1Sweep* s, uint32_t successor)
{
    const IrFunction* function = s->function;
    uint32_t* entry = s->entry + (uint64_t)successor * BUSTER_TIER1_SWEEP_LOCATIONS;
    uint64_t entered = 0;
    memset(entry, 0xff, BUSTER_TIER1_SWEEP_LOCATIONS * sizeof(uint32_t));
    // The slots that hold their values as it starts: this path's, of the values live into it.
    uint64_t* stored_in = &s->stored_in[(uint64_t)successor * s->words];
    const uint64_t* live_in = &s->live_in[(uint64_t)successor * s->words];
    for (uint32_t w = 0; w < s->words; w += 1)
    {
        stored_in[w] = s->stored[w] & live_in[w];
    }
    // The loop rule: into a loop that calls on most of its turns, a value in a register the calls clobber that lives
    // across one and is read less than once a turn starts in its slot. Its register would be loaded again on every
    // edge back to the header, read or not; from its slot it is loaded where a turn reads it.
    const bool calling = s->loop_calls[successor] != 0 && (s->off & BUSTER_TIER1_SWEEP_OFF_LOOP_RULE) == 0;
    for (uint64_t left = s->held; left != 0; left &= left - 1)
    {
        const uint32_t location = (uint32_t)__builtin_ctzll(left);
        const uint32_t holder = s->owner[location];
        if (tier1_sweep_live_in(s, successor, holder))
        {
            const bool clobbered = location >= 16 || (s->callee >> location & 1) == 0;
            if (calling && clobbered && (s->flags[holder] & BUSTER_TIER1_SWEEP_CROSSES) != 0 && (double)s->weight[holder] < s->frequency[successor])
            {
                const uint32_t id = s->global_ids[holder];
                tier1_sweep_home(s, holder);
                stored_in[id / 64] |= UINT64_C(1) << (id % 64);
            }
            else
            {
                entry[location] = holder;
                entered |= UINT64_C(1) << location;
            }
        }
    }
    for (uint32_t phi = function->block_offsets[successor]; phi < function->block_offsets[successor + 1] && function->op[phi] == IR_PHI; phi += 1)
    {
        if (s->plan->covered[phi] == 0 && (s->flags[phi] & BUSTER_TIER1_SWEEP_VALUE) != 0)
        {
            const uint32_t class = (s->flags[phi] & BUSTER_TIER1_SWEEP_FLOAT) != 0 ? BUSTER_TIER1_SWEEP_VECTOR : BUSTER_TIER1_SWEEP_GENERAL;
            const uint64_t candidates = s->allocatable & tier1_sweep_class_mask(class);
            const uint32_t operand = tier1_sweep_phi_operand(s->plan, phi, s->block);
            const uint32_t left = operand < s->count ? s->registers[operand] : UINT8_MAX;
            const uint64_t free = candidates & ~entered;
            // Whether it asks for a callee-saved register (tier1_sweep_keeps, of the entry state).
            const bool crosses = (s->flags[phi] & BUSTER_TIER1_SWEEP_CROSSES) != 0 &&
                                 ((s->callee & s->used_callee & free) != 0 || s->weight[phi] > BUSTER_TIER1_SWEEP_SAVE_WEIGHT || (s->off & BUSTER_TIER1_SWEEP_OFF_WEIGHTS) != 0);
            uint32_t victim = BUSTER_TIER1_SWEEP_NONE;
            for (uint64_t rest = free == 0 ? candidates : 0; rest != 0; rest &= rest - 1)
            {
                const uint32_t location = (uint32_t)__builtin_ctzll(rest);
                const uint32_t holder = entry[location];
                const bool other = !(function->op[holder] == IR_PHI && s->cfg->instruction_blocks[holder] == successor);
                // A value that costs nothing to bring back gives its register up before one that does.
                victim = other && (victim == BUSTER_TIER1_SWEEP_NONE || tier1_sweep_saved(s, holder)) ? location : victim;
            }
            // Its operand's register where that is free and of the kind it asks for, else a free one of that kind, else
            // its operand's, else any free one, else one a value live into the block gives up.
            const uint64_t preferred = crosses ? free & s->callee : free & ~s->callee;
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
                    stored_in[id / 64] |= UINT64_C(1) << (id % 64);
                }
                entry[location] = phi;
                entered |= UINT64_C(1) << location;
                s->phi_register[phi] = (uint8_t)location;
                s->used_callee |= location < 16 ? (uint32_t)(s->callee >> location & 1) << location : 0;
            }
            else
            {
                tier1_sweep_always(s, phi, BUSTER_TIER1_SWEEP_PHI_MEMORY);
            }
        }
    }
    s->entry_held[successor] = entered;
    s->entry_set[successor] = 1;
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
            if (s->registers[value] != UINT8_MAX && moves->store_count < BUSTER_TIER1_SWEEP_LOCATIONS)
            {
                tier1_sweep_home(s, value);
                moves->stores[moves->store_count] = value;
                moves->store_count += 1;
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

// The block's one edge: its moves, then a jump unless the successor is next.
static void tier1_sweep_branch(Tier1Sweep* s, uint32_t successor)
{
    Tier1SweepMoves moves;
    tier1_sweep_transfer(s, successor, &moves);
    tier1_sweep_moves(s, &moves);
    if (successor != s->block + 1)
    {
        tier1_sweep_jump(s, X86_FORM_JMP_REL8, successor);
    }
}

// A conditional branch: its comparison's records, then its jumps and its edges' stubs as tier1_emit_cfg_branch lays
// them out, an edge with moves being a split one.
static void tier1_sweep_conditional(Tier1Sweep* s, uint32_t node)
{
    const uint32_t block = s->block;
    const uint32_t e_true = s->cfg->successor_offsets[block];
    const uint32_t t = s->cfg->successors[e_true];
    const uint32_t f = s->cfg->successors[e_true + 1];
    LinkReference reference = { 0 };
    bool referenced = false;
    uint32_t object = BUSTER_IR_NONE;
    tier1_sweep_operands(s, node);
    const Tier1SelectRecords records = tier1_sweep_expand(s, node, &reference, &referenced, &object);
    const uint32_t compares = records.count >= 2 ? records.count - 2u : 0;
    const bool shaped = records.count >= 2 && (!referenced || reference.instruction < compares) && (!records.requested || records.request < compares);
    const uint16_t condition = shaped ? records.records[compares].form : X86_FORM_NONE;
    const uint16_t inverse = tier1_emit_cfg_inverse(condition);
    if (!shaped || inverse == X86_FORM_NONE)
    {
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_INVALID, node);
    }
    tier1_sweep_write(s, &records, compares, &reference, referenced, object);
    tier1_sweep_advance(s, node);
    tier1_sweep_retire(s, node);
    Tier1SweepMoves moves_true;
    Tier1SweepMoves moves_false;
    tier1_sweep_transfer(s, t, &moves_true);
    tier1_sweep_transfer(s, f, &moves_false);
    const bool split_true = !tier1_sweep_moves_empty(&moves_true);
    const bool split_false = !tier1_sweep_moves_empty(&moves_false);
    const bool reverse = (!split_true && !split_false && t == block + 1) || (split_true && (!split_false || f == block + 1));
    const uint32_t taken_block = reverse ? f : t;
    const uint32_t inline_block = reverse ? t : f;
    const bool taken_split = reverse ? split_false : split_true;
    const bool inline_split = reverse ? split_true : split_false;
    const Tier1SweepMoves* taken_moves = reverse ? &moves_false : &moves_true;
    const Tier1SweepMoves* inline_moves = reverse ? &moves_true : &moves_false;
    if (s->error == TIER1_EMIT_OK)
    {
        // The taken edge's stub comes after everything else: its number is the next one's but for the inline stub's.
        const uint32_t taken_stub = s->stub_count + (inline_split ? 1u : 0u);
        tier1_sweep_jump(s, reverse ? inverse : condition, taken_split ? BUSTER_TIER1_EMIT_CFG_STUB | taken_stub : taken_block);
        if (inline_split)
        {
            tier1_sweep_stub(s);
            tier1_sweep_moves(s, inline_moves);
        }
        if (inline_block != block + 1 || taken_split)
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
            if (taken_block != block + 1)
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
        back |= edges >= 32 && cfg->successors[e_first + e] <= block;
    }
    tier1_sweep_write(s, &records, records.count, &reference, referenced, object);
    const uint32_t after = s->buffer.count;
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
        if (node != BUSTER_TIER1_SWEEP_NONE && free != 0 && (s->flags[node] & BUSTER_TIER1_SWEEP_CROSSES) != 0 && s->weight[node] > BUSTER_TIER1_SWEEP_SAVE_WEIGHT)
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
        s->registers[entry[location]] = (uint8_t)location;
        s->next_use[entry[location]] = BUSTER_TIER1_SWEEP_FAR;
    }
    for (uint32_t k = s->first_offsets[block]; k < s->first_offsets[block + 1]; k += 1)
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
    const uint32_t e_first = s->cfg->successor_offsets[block];
    const uint32_t edges = s->cfg->successor_offsets[block + 1] - e_first;
    tier1_sweep_start(s, block);
    s->block_branches[2 * block] = s->buffer.branch_count;
    s->block_exits[2 * block] = s->exit_count;
    s->block_references[2 * block] = s->emitted->reference_count;
    for (uint32_t node = first; node < end && s->error == TIER1_EMIT_OK; node += 1)
    {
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
    s->block_exits[2 * block + 1] = s->exit_count;
    s->block_references[2 * block + 1] = s->emitted->reference_count;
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
    uint32_t exits;
};

// The stores of the values listed from `head`, each from the register it is defined in to its slot.
static void tier1_sweep_stores(Tier1Sweep* s, Tier1SweepCopy* copy, uint32_t head)
{
    const Tier1Frame* frame = copy->frame;
    for (uint32_t value = head; value != BUSTER_TIER1_SWEEP_NONE && s->error == TIER1_EMIT_OK; value = copy->next[value])
    {
        const uint32_t location = s->def_register[value];
        const X86Instruction store = {
            .displacement = s->home[value] < frame->count ? frame->offset[s->home[value]] : 0,
            .reg = (uint8_t)(location & 15),
            .rm = (uint8_t)frame->base_register,
            .mode = BUSTER_X86_MEMORY_BASE,
            .form = location >= 32 ? tier1_select_class_forms(s->home[value] < s->slot_count && s->slot_wide[s->home[value]] != 0 ? 16 : 8, s->encoding)->store : X86_FORM_MOV_RM64_R64,
        };
        if (s->home[value] >= frame->count || !tier1_emit_append(copy->final, store))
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
    // The frame: the values' slots, the temporary slots used, then the frame objects, every one live throughout.
    const uint32_t temporaries = (uint32_t)__builtin_popcount(s->temporaries);
    const uint32_t items = s->slot_count + temporaries + function->slot_count;
    uint32_t* starts = ir_allocate(s->scratch, (uint64_t)items + 1, 4, &ok);
    uint32_t* ends = ir_allocate(s->scratch, (uint64_t)items + 1, 4, &ok);
    uint32_t* sizes = ir_allocate(s->scratch, (uint64_t)items + 1, 4, &ok);
    uint32_t* alignments = ir_allocate(s->scratch, (uint64_t)items + 1, 4, &ok);
    for (uint32_t i = 0; ok && i < items; i += 1)
    {
        const bool object = i >= s->slot_count + temporaries;
        const IrSlot* slot = object ? &function->slots[i - s->slot_count - temporaries] : NULL;
        starts[i] = 0;
        ends[i] = 1;
        // A value's slot, or a class's temporary (the general class's first): 16 bytes for a vector, 8 for any other.
        const bool wide = i < s->slot_count ? s->slot_wide[i] != 0 : !object && s->wide && (s->temporaries >> BUSTER_TIER1_SWEEP_VECTOR & 1) != 0 && i == s->slot_count + temporaries - 1;
        sizes[i] = object ? (slot->size != 0 ? (uint32_t)slot->size : 1) : wide ? 16 : 8;
        alignments[i] = object ? (slot->alignment != 0 ? slot->alignment : 1) : wide ? 16 : 8;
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
    const Tier1Frame* frame = &emitted->frame;
    const bool based = frame->base_register == X86_REGISTER_RSP && !frame->realigned;
    if (ok && s->error == TIER1_EMIT_OK && !based)
    {
        s->refusal = TIER1_SWEEP_FRAME;
        BUSTER_TIER1_SWEEP_FAIL(s, TIER1_EMIT_UNSUPPORTED, BUSTER_IR_NONE);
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
        const uint32_t item = patch.kind == BUSTER_TIER1_SWEEP_PATCH_SLOT ? patch.index : patch.kind == BUSTER_TIER1_SWEEP_PATCH_TEMPORARY ? s->slot_count + temporary : s->slot_count + temporaries + patch.index;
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
            uint32_t* head = kind == BUSTER_TIER1_SWEEP_ANCHOR_AFTER ? &after[index] : kind == BUSTER_TIER1_SWEEP_ANCHOR_BLOCK ? &at_block[index] : &at_entry;
            // A value some path needs in memory that no block defines (an unreachable reader's): nothing to store.
            if (kind != BUSTER_TIER1_SWEEP_ANCHOR_NONE)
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
    Tier1SweepCopy copy = { .final = &final, .frame = frame, .after = after, .before = before, .next = next, .map = map, .branch_new = branch_new };
    // The entry's records, then the parameters' stores, then each block: the stores at its start, then its records.
    if (s->error == TIER1_EMIT_OK)
    {
        tier1_sweep_copy(s, &copy, 0, s->block_first[0], 0, 0, 0, 0);
        tier1_sweep_stores(s, &copy, at_entry);
    }
    for (uint32_t block = 0; s->error == TIER1_EMIT_OK && block < blocks; block += 1)
    {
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
        // The references in the code's order, which the encoder's fixups follow: block by block as the layout has them.
        uint32_t placed = 0;
        for (uint32_t block = 0; block < blocks && references != NULL; block += 1)
        {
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
        emitted->dispatch_after = emitted->dispatch_after != 0 && emitted->dispatch_after != UINT32_MAX ? map[emitted->dispatch_after] : emitted->dispatch_after;
        emitted->frame_events = final.events;
        emitted->frame_event_count = final.event_count;
        emitted->spill_stores += stores;
        emitted->allocation.spill_count = s->slot_count;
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
        for (uint32_t node = 0; node < count; node += 1)
        {
            calls += plan->covered[node] == 0 && tier1_select_function_call(function, node) ? 1 : 0;
            fixed += plan->covered[node] == 0 && tier1_select_fixed_registers(plan->patterns[node].rule) != 0 ? 1 : 0;
            returns += function->op[node] == IR_RET ? 1 : 0;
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
        s->first_offsets = ir_allocate(scratch, (uint64_t)blocks + 1, 4, &ok);
        s->first_values = ir_allocate(scratch, (uint64_t)uses + 1, 4, &ok);
        s->first_positions = ir_allocate(scratch, (uint64_t)uses + 1, 4, &ok);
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
        s->phi_of = ir_allocate_written(scratch, (uint64_t)count + 1, 4, &ok);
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
            memset(s->phi_of, 0xff, ((uint64_t)count + 1) * 4);
            memset(s->phi_register, 0xff, (uint64_t)count + 1);
            memset(s->def_next, 0xff, ((uint64_t)count + 1) * 4);
            memset(s->home, 0xff, ((uint64_t)count + 1) * 4);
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
            }
            if (!tier1_sweep_order(s) || !tier1_sweep_liveness(s) || !tier1_sweep_loops(s))
            {
                s->refusal = TIER1_SWEEP_SIZE;
                s->error = TIER1_EMIT_UNSUPPORTED;
            }
        }
        if (s->error == TIER1_EMIT_OK)
        {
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
