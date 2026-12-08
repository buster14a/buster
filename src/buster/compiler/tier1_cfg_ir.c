// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// tier1_cfg.c's allocation problems from the shared IR (#140's corpus validity): a promoted function's blocks,
// values, uses, phis and clobbers under a model of x86-64 and the System V convention, until Tier 1's selector makes
// its machine records' problems for general CFGs. Include after ir.c and tier1_cfg.c.
//
// The model:
// - Blocks in the IR's order, which is its layout, and an empty entry before them where the IR's entry has
//   predecessors (Tier1CfgInput's entry has none). A non-phi instruction occupies two positions, its uses' and its
//   result's. A call, an integer division or remainder and a shift by a count that isn't a constant occupy three, the
//   middle one clobbering what the instruction clobbers, so that a value live across it keeps out of those registers:
//   a call the caller-saved general registers and every vector and opmask register, a division rax and rdx, a shift
//   rcx. A phi occupies none: it is defined at its block's start.
// - A value per instruction whose result is an integer of up to 64 bits or a pointer (general registers), a float, a
//   double or a vector of 16, 32 or 64 bytes (vector registers), or a mask of 8 to 64 bits (opmask registers, #179). A
//   function with a 128-bit integer or a long double is refused: the classes don't model them.
// - Constants, symbol and slot addresses and undefined values are rematerializable.
// - Every use but a phi's: one in operand a, or a store's value, needs a register; any other may be a memory operand.
//   A mask's every use needs one: the opmask instructions have no memory operand but kmov's, and a write mask is a
//   register.
// - Registers: every general register but rsp and r11, the scratch; xmm0 to xmm14, xmm15 the scratch; k1 to k7, k0
//   the scratch (it can't be a write mask).
// - Slot widths by type (tier1_cfg_ir_width), so that a phi web's spilled values share a slot as Tier 1's do (#1216).
//
// This is test and measurement tooling outside the compile path, with no vector path of its own, but for the joins'
// position table (tier1_cfg_ir_join_enter), which tier1_emit_cfg_problem's phis share (#4408).

#define BUSTER_TIER1_CFG_IR_GPR_REGISTERS 0xf7efu
#define BUSTER_TIER1_CFG_IR_GPR_SCRATCH 11
#define BUSTER_TIER1_CFG_IR_VECTOR_REGISTERS 0x7fffu
#define BUSTER_TIER1_CFG_IR_VECTOR_SCRATCH 15
#define BUSTER_TIER1_CFG_IR_MASK_REGISTERS 0xfeu
#define BUSTER_TIER1_CFG_IR_MASK_SCRATCH 0
// tier1_cfg_ir_class's answers past the allocator's classes: an instruction without a value, and a value of a type the
// model has no class for.
#define BUSTER_TIER1_CFG_IR_NO_VALUE BUSTER_TIER1_ALLOCATE_CLASSES
#define BUSTER_TIER1_CFG_IR_NO_CLASS (BUSTER_TIER1_ALLOCATE_CLASSES + 1)
// rax, rcx, rdx, rsi, rdi, r8, r9 and r10: r11, the other caller-saved one, is the scratch.
#define BUSTER_TIER1_CFG_IR_CALL_CLOBBERS 0x07c7u

typedef enum Tier1CfgIrStatus
{
    TIER1_CFG_IR_OK,
    // A value of a type the model has no class for.
    TIER1_CFG_IR_UNSUPPORTED,
    TIER1_CFG_IR_MEMORY,
    // The IR doesn't verify.
    TIER1_CFG_IR_INVALID,
} Tier1CfgIrStatus;

typedef struct Tier1CfgIrProblem Tier1CfgIrProblem;
struct Tier1CfgIrProblem
{
    Tier1CfgInput input;
    // Each IR instruction's value, or BUSTER_TIER1_CFG_NONE.
    uint32_t* values;
    uint32_t instructions;
    // 1 where the model added an entry before the IR's.
    uint32_t added_entry;
};

// A join's position table (#4408), which turns its phis' (predecessor, value) pairs into operands in its predecessor
// row's order with one pass over each phi's pairs, where a scan of every pair for each predecessor read K·P² pairs at a
// join of P predecessors and K phis. `slots` has an entry per IR block, 0 but while a join is entered:
// tier1_cfg_ir_join_enter sets each block of the row `predecessors[0, width)` (IR blocks plus `added`; an entry naming
// no IR block, the added entry, names none) to one past the first index naming it, and `firsts[j]` to that first index
// of the block row j names, so that a block the row names twice (two edges from one block) takes its operand once.
static void tier1_cfg_ir_join_enter(const uint32_t* predecessors, uint32_t width, uint32_t added, uint32_t block_count, uint32_t* slots, uint32_t* firsts)
{
    for (uint32_t j = 0; j < width; j += 1)
    {
        const uint32_t source = predecessors[j] - added;
        const uint32_t slot = source < block_count ? slots[source] : 0;
        const uint32_t first = slot != 0 ? slot - 1 : j;
        firsts[j] = first;
        if (source < block_count)
        {
            slots[source] = first + 1;
        }
    }
}

// Clears the row's entries of `slots` (tier1_cfg_ir_join_enter), for the next join.
static void tier1_cfg_ir_join_leave(const uint32_t* predecessors, uint32_t width, uint32_t added, uint32_t block_count, uint32_t* slots)
{
    for (uint32_t j = 0; j < width; j += 1)
    {
        const uint32_t source = predecessors[j] - added;
        if (source < block_count)
        {
            slots[source] = 0;
        }
    }
}

// Phi `node`'s incoming instruction along each predecessor of the entered join (tier1_cfg_ir_join_enter), into
// `incoming[0, width)`: the value of its last pair from that predecessor, as the scan that read every pair for each
// predecessor kept, or BUSTER_IR_NONE where it has none. A pair from a block the row doesn't name is no operand.
static void tier1_cfg_ir_phi_incoming(const IrFunction* function, uint32_t node, const uint32_t* slots, const uint32_t* firsts, uint32_t width, uint32_t* incoming)
{
    for (uint32_t j = 0; j < width; j += 1)
    {
        incoming[j] = BUSTER_IR_NONE;
    }
    const uint32_t* pairs = function->extra + function->a[node];
    for (uint32_t pair = 0; pair < function->b[node]; pair += 1)
    {
        const uint32_t source = pairs[2 * (uint64_t)pair];
        const uint32_t slot = source < function->block_count ? slots[source] : 0;
        if (slot != 0)
        {
            incoming[slot - 1] = pairs[2 * (uint64_t)pair + 1];
        }
    }
    // A repeated predecessor's operand is its first index's, which precedes it.
    for (uint32_t j = 0; j < width; j += 1)
    {
        incoming[j] = incoming[firsts[j]];
    }
}

// An IR type's class: the allocator's (general, vector, mask), BUSTER_TIER1_CFG_IR_NO_VALUE, or
// BUSTER_TIER1_CFG_IR_NO_CLASS for a type the model has none for.
static uint32_t tier1_cfg_ir_class(uint8_t type)
{
    uint32_t class = BUSTER_TIER1_CFG_IR_NO_CLASS;
    if (type == IR_VOID)
    {
        class = BUSTER_TIER1_CFG_IR_NO_VALUE;
    }
    else if (type == IR_I1 || type == IR_I8 || type == IR_I16 || type == IR_I32 || type == IR_I64 || type == IR_PTR)
    {
        class = BUSTER_TIER1_ALLOCATE_GPR;
    }
    else if (type == IR_F32 || type == IR_F64 || type == IR_V4I32 || type == IR_V8I32 || type == IR_V16I32)
    {
        class = BUSTER_TIER1_ALLOCATE_VECTOR;
    }
    else if (type == IR_M8 || type == IR_M16 || type == IR_M32 || type == IR_M64)
    {
        class = BUSTER_TIER1_ALLOCATE_MASK;
    }
    return class;
}

// A value's slot bytes under the model, which a phi web shares a slot at (tier1_cfg_share_slots, #1216).
static uint8_t tier1_cfg_ir_width(uint8_t type)
{
    uint8_t width = 8;
    if (type == IR_I1 || type == IR_I8 || type == IR_M8)
    {
        width = 1;
    }
    else if (type == IR_I16 || type == IR_M16)
    {
        width = 2;
    }
    else if (type == IR_I32 || type == IR_F32 || type == IR_M32)
    {
        width = 4;
    }
    else if (type == IR_V4I32 || type == IR_V8I32 || type == IR_V16I32)
    {
        width = type == IR_V4I32 ? 16 : type == IR_V8I32 ? 32 : 64;
    }
    return width;
}

// Each class's registers instruction i clobbers between its uses and its result: a call every caller-saved one (all of
// the vector and opmask registers), a division rax and rdx, a shift by a register rcx. Whether it clobbers any.
static bool tier1_cfg_ir_clobbers(const IrFunction* function, uint32_t i, uint32_t* clobbers)
{
    const uint8_t op = function->op[i];
    const bool scalar = tier1_cfg_ir_class(function->type[i]) == BUSTER_TIER1_ALLOCATE_GPR;
    clobbers[BUSTER_TIER1_ALLOCATE_GPR] = 0;
    clobbers[BUSTER_TIER1_ALLOCATE_VECTOR] = 0;
    clobbers[BUSTER_TIER1_ALLOCATE_MASK] = 0;
    if (op == IR_CALL || op == IR_CALL_INDIRECT)
    {
        clobbers[BUSTER_TIER1_ALLOCATE_GPR] = BUSTER_TIER1_CFG_IR_CALL_CLOBBERS;
        clobbers[BUSTER_TIER1_ALLOCATE_VECTOR] = BUSTER_TIER1_CFG_IR_VECTOR_REGISTERS;
        clobbers[BUSTER_TIER1_ALLOCATE_MASK] = BUSTER_TIER1_CFG_IR_MASK_REGISTERS;
    }
    else if (scalar && (op == IR_SDIV || op == IR_UDIV || op == IR_SREM || op == IR_UREM))
    {
        clobbers[BUSTER_TIER1_ALLOCATE_GPR] = 0x5u;
    }
    else if (scalar && (op == IR_SHL || op == IR_LSHR || op == IR_ASHR) && function->op[function->b[i]] != IR_CONST)
    {
        clobbers[BUSTER_TIER1_ALLOCATE_GPR] = 0x2u;
    }
    return (clobbers[BUSTER_TIER1_ALLOCATE_GPR] | clobbers[BUSTER_TIER1_ALLOCATE_VECTOR] | clobbers[BUSTER_TIER1_ALLOCATE_MASK]) != 0;
}

// A class's allocatable registers in the model.
static uint32_t tier1_cfg_ir_registers(uint32_t class)
{
    return class == BUSTER_TIER1_ALLOCATE_GPR ? BUSTER_TIER1_CFG_IR_GPR_REGISTERS : class == BUSTER_TIER1_ALLOCATE_VECTOR ? BUSTER_TIER1_CFG_IR_VECTOR_REGISTERS : BUSTER_TIER1_CFG_IR_MASK_REGISTERS;
}

static bool tier1_cfg_ir_rematerializable(uint8_t op)
{
    return op == IR_CONST || op == IR_VCONST || op == IR_UNDEF || op == IR_SYMBOL_ADDR || op == IR_STACK_ADDR;
}

// The allocation problem of a promoted `function`, in `arena`; `scratch` holds the CFG and use lists while it is
// built. On failure both arenas' lengths are as they were.
static Tier1CfgIrStatus tier1_cfg_from_ir(const IrFunction* function, Arena* arena, Arena* scratch, Tier1CfgIrProblem* problem)
{
    const uint64_t arena_saved = arena->length;
    const uint64_t scratch_saved = scratch->length;
    Tier1CfgIrStatus status = TIER1_CFG_IR_INVALID;
    IrCfg cfg = { 0 };
    IrUses uses = { 0 };
    // The CFG and use lists in scratch, their temporaries in the arena, which they give back.
    bool ready = ir_build_cfg(function, scratch, arena, &cfg) == IR_OK && ir_build_uses(function, scratch, arena, &uses) == IR_OK;
    const uint32_t count = function->instruction_count;
    const uint32_t added = ready && cfg.predecessor_offsets[1] != 0 ? 1 : 0;
    const uint32_t blocks = function->block_count + added;
    const uint32_t edges = cfg.edge_count + added;
    // Each instruction's value and positions, and the problem's sizes.
    uint32_t* values = ready ? arena_push_array(arena, (uint64_t)count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* use_positions_of = ready ? arena_push_array(scratch, (uint64_t)count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* definitions_of = ready ? arena_push_array(scratch, (uint64_t)count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* block_starts = ready ? arena_push_array(arena, (uint64_t)blocks + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    ready = ready && values != 0 && use_positions_of != 0 && definitions_of != 0 && block_starts != 0;
    status = ready ? TIER1_CFG_IR_OK : status;
    uint32_t value_count = 0;
    uint32_t use_count = 0;
    uint32_t phi_count = 0;
    uint32_t operand_count = 0;
    uint32_t fixed_count = 0;
    uint64_t position = added != 0 ? 2 : 0;
    for (uint32_t i = 0; ready && i < count; i += 1)
    {
        const uint32_t class = tier1_cfg_ir_class(function->type[i]);
        status = class == BUSTER_TIER1_CFG_IR_NO_CLASS ? TIER1_CFG_IR_UNSUPPORTED : status;
        values[i] = class < BUSTER_TIER1_ALLOCATE_CLASSES ? value_count : BUSTER_TIER1_CFG_NONE;
        value_count += class < BUSTER_TIER1_ALLOCATE_CLASSES;
    }
    ready = ready && status == TIER1_CFG_IR_OK;
    if (ready)
    {
        block_starts[0] = 0;
        for (uint32_t b = 0; b < function->block_count; b += 1)
        {
            block_starts[b + added] = (uint32_t)position;
            for (uint32_t i = function->block_offsets[b]; i < function->block_offsets[b + 1]; i += 1)
            {
                if (function->op[i] == IR_PHI)
                {
                    use_positions_of[i] = BUSTER_TIER1_CFG_NONE;
                    definitions_of[i] = block_starts[b + added];
                    phi_count += values[i] != BUSTER_TIER1_CFG_NONE;
                    operand_count += values[i] != BUSTER_TIER1_CFG_NONE ? function->b[i] : 0;
                }
                else
                {
                    uint32_t clobbers[BUSTER_TIER1_ALLOCATE_CLASSES];
                    const uint32_t width = tier1_cfg_ir_clobbers(function, i, clobbers) ? 3 : 2;
                    use_positions_of[i] = (uint32_t)position;
                    definitions_of[i] = (uint32_t)position + width - 1;
                    for (uint32_t class = 0; class < BUSTER_TIER1_ALLOCATE_CLASSES; class += 1)
                    {
                        fixed_count += clobbers[class] != 0;
                    }
                    position += width;
                }
            }
        }
        block_starts[blocks] = (uint32_t)(position < BUSTER_TIER1_ALLOCATE_MAX_POSITIONS ? position : BUSTER_TIER1_ALLOCATE_MAX_POSITIONS);
        ready = position < BUSTER_TIER1_ALLOCATE_MAX_POSITIONS;
        status = ready ? status : TIER1_CFG_IR_UNSUPPORTED;
    }
    // Ordinary uses: each value's, in instruction and operand order, which is position order.
    for (uint32_t i = 0; ready && i < count; i += 1)
    {
        for (uint32_t u = uses.offsets[i]; values[i] != BUSTER_TIER1_CFG_NONE && u < uses.offsets[i + 1]; u += 1)
        {
            use_count += function->op[uses.uses[u].instruction] != IR_PHI;
        }
    }
    uint8_t* classes = ready ? arena_push(arena, (uint64_t)value_count + 1, 1) : 0;
    uint32_t* allowed = ready ? arena_push_array(arena, (uint64_t)value_count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* definitions = ready ? arena_push_array(arena, (uint64_t)value_count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint8_t* rematerializable = ready ? arena_push(arena, (uint64_t)value_count + 1, 1) : 0;
    uint8_t* slot_widths = ready ? arena_push(arena, (uint64_t)value_count + 1, 1) : 0;
    uint32_t* use_offsets = ready ? arena_push_array(arena, (uint64_t)value_count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* use_positions = ready ? arena_push_array(arena, (uint64_t)use_count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint8_t* use_required = ready ? arena_push(arena, (uint64_t)use_count + 1, 1) : 0;
    uint32_t* successor_offsets = ready ? arena_push_array(arena, (uint64_t)blocks + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* successors = ready ? arena_push_array(arena, (uint64_t)edges + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* predecessor_offsets = ready ? arena_push_array(arena, (uint64_t)blocks + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* predecessors = ready ? arena_push_array(arena, (uint64_t)edges + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* phi_offsets = ready ? arena_push_array(arena, (uint64_t)blocks + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* phi_values = ready ? arena_push_array(arena, (uint64_t)phi_count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* phi_operand_offsets = ready ? arena_push_array(arena, (uint64_t)phi_count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* phi_operands = ready ? arena_push_array(arena, (uint64_t)operand_count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* fixed_starts = ready ? arena_push_array(arena, (uint64_t)fixed_count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* fixed_ends = ready ? arena_push_array(arena, (uint64_t)fixed_count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* fixed_registers = ready ? arena_push_array(arena, (uint64_t)fixed_count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint8_t* fixed_classes = ready ? arena_push(arena, (uint64_t)fixed_count + 1, 1) : 0;
    // The joins' position table (tier1_cfg_ir_join_enter): an entry per IR block, cleared, and one per edge.
    uint32_t* join_slots = ready ? arena_push_array(scratch, (uint64_t)function->block_count + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    uint32_t* join_firsts = ready ? arena_push_array(scratch, (uint64_t)edges + 1, sizeof(uint32_t), _Alignof(uint32_t)) : 0;
    if (join_slots != 0)
    {
        memset(join_slots, 0, ((uint64_t)function->block_count + 1) * sizeof(uint32_t));
    }
    ready = ready && join_slots != 0 && join_firsts != 0 && classes != 0 && allowed != 0 && definitions != 0 && rematerializable != 0 && slot_widths != 0 && use_offsets != 0 && use_positions != 0 && use_required != 0 && successor_offsets != 0 && successors != 0 && predecessor_offsets != 0 && predecessors != 0 && phi_offsets != 0 && phi_values != 0 && phi_operand_offsets != 0 && phi_operands != 0 && fixed_starts != 0 && fixed_ends != 0 && fixed_registers != 0 && fixed_classes != 0;
    status = ready || status != TIER1_CFG_IR_OK ? status : TIER1_CFG_IR_MEMORY;
    if (ready)
    {
        uint32_t use = 0;
        uint32_t fixed = 0;
        for (uint32_t i = 0; i < count; i += 1)
        {
            const uint32_t v = values[i];
            if (v != BUSTER_TIER1_CFG_NONE)
            {
                classes[v] = (uint8_t)tier1_cfg_ir_class(function->type[i]);
                allowed[v] = tier1_cfg_ir_registers(classes[v]);
                definitions[v] = definitions_of[i];
                rematerializable[v] = tier1_cfg_ir_rematerializable(function->op[i]);
                slot_widths[v] = tier1_cfg_ir_width(function->type[i]);
                use_offsets[v] = use;
                for (uint32_t u = uses.offsets[i]; u < uses.offsets[i + 1]; u += 1)
                {
                    const uint32_t user = uses.uses[u].instruction;
                    if (function->op[user] != IR_PHI)
                    {
                        use_positions[use] = use_positions_of[user];
                        use_required[use] = uses.uses[u].operand == 0 || function->op[user] == IR_STORE || ir_masked_access(function->op[user]) ||
                                            classes[v] == BUSTER_TIER1_ALLOCATE_MASK;
                        use += 1;
                    }
                }
            }
            uint32_t clobbers[BUSTER_TIER1_ALLOCATE_CLASSES] = { 0 };
            if (function->op[i] != IR_PHI)
            {
                tier1_cfg_ir_clobbers(function, i, clobbers);
            }
            for (uint32_t class = 0; class < BUSTER_TIER1_ALLOCATE_CLASSES; class += 1)
            {
                if (clobbers[class] != 0)
                {
                    fixed_starts[fixed] = use_positions_of[i] + 1;
                    fixed_ends[fixed] = use_positions_of[i] + 2;
                    fixed_registers[fixed] = clobbers[class];
                    fixed_classes[fixed] = (uint8_t)class;
                    fixed += 1;
                }
            }
        }
        use_offsets[value_count] = use;
        // Edges: the added entry's to the IR's, then the IR's, each block one later.
        uint32_t edge = 0;
        successor_offsets[0] = 0;
        if (added != 0)
        {
            successors[0] = 1;
            edge = 1;
        }
        for (uint32_t b = 0; b < function->block_count; b += 1)
        {
            successor_offsets[b + added] = edge;
            for (uint32_t e = cfg.successor_offsets[b]; e < cfg.successor_offsets[b + 1]; e += 1)
            {
                successors[edge] = cfg.successors[e] + added;
                edge += 1;
            }
        }
        successor_offsets[blocks] = edge;
        edge = 0;
        predecessor_offsets[0] = 0;
        for (uint32_t b = 0; b < function->block_count; b += 1)
        {
            predecessor_offsets[b + added] = edge;
            if (added != 0 && b == 0)
            {
                predecessors[edge] = 0;
                edge += 1;
            }
            for (uint32_t e = cfg.predecessor_offsets[b]; e < cfg.predecessor_offsets[b + 1]; e += 1)
            {
                predecessors[edge] = cfg.predecessors[e] + added;
                edge += 1;
            }
        }
        predecessor_offsets[blocks] = edge;
        // Phis, each operand in its block's predecessor order: the IR's pairs name each predecessor once. One pass over
        // each phi's pairs through the join's position table (#4408, tier1_cfg_ir_join_enter).
        uint32_t phi = 0;
        uint32_t operand = 0;
        phi_offsets[0] = 0;
        for (uint32_t b = 0; b < function->block_count; b += 1)
        {
            phi_offsets[b + added] = phi;
            const uint32_t* row = cfg.predecessors + cfg.predecessor_offsets[b];
            const uint32_t width = cfg.predecessor_offsets[b + 1] - cfg.predecessor_offsets[b];
            tier1_cfg_ir_join_enter(row, width, 0, function->block_count, join_slots, join_firsts);
            for (uint32_t i = function->block_offsets[b]; i < function->block_offsets[b + 1] && function->op[i] == IR_PHI; i += 1)
            {
                if (values[i] != BUSTER_TIER1_CFG_NONE)
                {
                    phi_values[phi] = values[i];
                    phi_operand_offsets[phi] = operand;
                    uint32_t* operands = phi_operands + operand;
                    tier1_cfg_ir_phi_incoming(function, i, join_slots, join_firsts, width, operands);
                    for (uint32_t j = 0; j < width; j += 1)
                    {
                        operands[j] = operands[j] != BUSTER_IR_NONE ? values[operands[j]] : BUSTER_TIER1_CFG_NONE;
                    }
                    operand += width;
                    phi += 1;
                }
            }
            tier1_cfg_ir_join_leave(row, width, 0, function->block_count, join_slots);
        }
        phi_offsets[blocks] = phi;
        phi_operand_offsets[phi] = operand;
        problem->input = (Tier1CfgInput){
            .block_starts = block_starts,
            .successor_offsets = successor_offsets,
            .successors = successors,
            .predecessor_offsets = predecessor_offsets,
            .predecessors = predecessors,
            .classes = classes,
            .allowed_registers = allowed,
            .definitions = definitions,
            .rematerializable = rematerializable,
            .slot_widths = slot_widths,
            .use_offsets = use_offsets,
            .use_positions = use_positions,
            .use_required = use_required,
            .phi_offsets = phi_offsets,
            .phi_values = phi_values,
            .phi_operand_offsets = phi_operand_offsets,
            .phi_operands = phi_operands,
            .block_count = blocks,
            .edge_count = edges,
            .value_count = value_count,
            .use_count = use,
            .phi_count = phi,
            .position_count = block_starts[blocks],
            .registers = {
                BUSTER_TIER1_CFG_IR_GPR_REGISTERS,
                BUSTER_TIER1_CFG_IR_VECTOR_REGISTERS,
                BUSTER_TIER1_CFG_IR_MASK_REGISTERS,
            },
            .room_registers = {
                BUSTER_TIER1_CFG_IR_GPR_REGISTERS,
                BUSTER_TIER1_CFG_IR_VECTOR_REGISTERS,
                BUSTER_TIER1_CFG_IR_MASK_REGISTERS,
            },
            .scratch_registers = {
                BUSTER_TIER1_CFG_IR_GPR_SCRATCH,
                BUSTER_TIER1_CFG_IR_VECTOR_SCRATCH,
                BUSTER_TIER1_CFG_IR_MASK_SCRATCH,
            },
            .fixed = {
                .starts = fixed_starts,
                .ends = fixed_ends,
                .registers = fixed_registers,
                .classes = fixed_classes,
                .count = fixed,
            },
        };
        problem->values = values;
        problem->instructions = count;
        problem->added_entry = added;
    }
    if (status != TIER1_CFG_IR_OK)
    {
        arena_pop_to(arena, arena_saved);
    }
    arena_pop_to(scratch, scratch_saved);
    return status;
}
