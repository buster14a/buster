// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Promote the shared IR's typed, private stack slots through ssa.c. Include after ir.c and ssa.c. All instruction
// operands remain visible to the IR verifier: the local-promotion view hides them only while constructing phis.
// The completed entry block must have no incoming edges; ir_lower.c supplies a separate parameter preheader.
// An untyped temporary (a depth slot) whose accesses all agree on one scalar type promotes with it; other untyped
// slots, volatile accesses and every observed escape stay in memory. A TEMPORARY flag alone is harmless.
// Calls, existing phis and switches receive independent extra slices, even when their input slices overlapped.
//
// Input and result descriptors are distinct; input columns are immutable. Output and scratch must be distinct,
// nonoverlapping arenas that own no input. On failure the output length and *result are unchanged; scratch is
// restored on every path. Both constructors remove unreachable blocks, compact promoted slots and validate the
// final IR with scalar and vector dominance checks. Existing phis are preserved after removing dead incoming edges;
// the SSA constructor's trivial-phi cleanup applies to its newly created phis.

_Static_assert(IR_VOID == BUSTER_SSA_TYPE_VOID && IR_I1 == BUSTER_SSA_TYPE_I1 && IR_I8 == BUSTER_SSA_TYPE_I8 && IR_I16 == BUSTER_SSA_TYPE_I16 && IR_I32 == BUSTER_SSA_TYPE_I32 && IR_I64 == BUSTER_SSA_TYPE_I64 && IR_I128 == BUSTER_SSA_TYPE_I128 && IR_F32 == BUSTER_SSA_TYPE_F32 && IR_F64 == BUSTER_SSA_TYPE_F64 && IR_F80 == BUSTER_SSA_TYPE_F80 && IR_PTR == BUSTER_SSA_TYPE_PTR, "SSA and IR scalar types must agree");
_Static_assert(IR_V4I32 == BUSTER_SSA_TYPE_V4I32 && IR_V8I32 == BUSTER_SSA_TYPE_V8I32 && IR_V16I32 == BUSTER_SSA_TYPE_V16I32 && IR_M8 == BUSTER_SSA_TYPE_M8 &&
                   IR_M16 == BUSTER_SSA_TYPE_M16 && IR_M32 == BUSTER_SSA_TYPE_M32 && IR_M64 == BUSTER_SSA_TYPE_M64 && IR_TYPE_COUNT == BUSTER_SSA_TYPE_AGGREGATE,
               "SSA and IR vector and mask types must agree, the aggregate past them");

static __attribute__((unused)) IrCheck ssa_ir_promote(const IrFunction* input, Arena* output, Arena* scratch, IrFunction* result);
// Promotion with ssa.c's verifier run on the core's view of the function and its result before the IR is built (#134's
// tests): every use dominated by its definition, a phi operand per predecessor, no trivial phi, and its
// reaching-definition equations. `*verified` is its check, whose rule names what failed (SSA_OK with no rule if the
// promotion failed before it), and a failure fails the promotion as IR_ERROR_PHI (or as the memory's).
static __attribute__((unused)) IrCheck ssa_ir_promote_verified(const IrFunction* input, Arena* output, Arena* scratch, IrFunction* result, SsaCheck* verified);

typedef struct SsaIrWork SsaIrWork;
struct SsaIrWork
{
    const IrFunction* input;
    Arena* scratch;
    IrCfg cfg;
    SsaInput source;
    SsaWork work;
    SsaResult ssa;
    uint8_t* kinds;
    uint32_t* locals;
    uint32_t* operands;
    uint8_t* local_types;
    uint8_t* local_flags;
    uint8_t* keep;
    uint32_t* blocks;
    uint32_t* values;
    uint32_t* slots;
    uint32_t* phi_offsets;
    uint32_t* phi_indices;
    IrSizes sizes;
};

static bool ssa_ir_overlap(const void* first, uint64_t first_bytes, const void* second, uint64_t second_bytes)
{
    const uintptr_t a = (uintptr_t)first;
    const uintptr_t b = (uintptr_t)second;
    return first_bytes != 0 && second_bytes != 0 && (a <= b ? b - a < first_bytes : a - b < second_bytes);
}

static bool ssa_ir_arena_valid(const Arena* arena)
{
    return arena != 0 && arena->length <= arena->capacity && (arena->capacity == 0 || arena->base != 0) && arena->capacity <= UINTPTR_MAX - (uintptr_t)arena->base;
}

static bool ssa_ir_owned(const Arena* arena, const void* data, uint64_t count, uint64_t bytes)
{
    return ssa_ir_overlap(arena->base, arena->capacity, data, count * bytes);
}

static bool ssa_ir_conflict(const IrFunction* f, const Arena* arena)
{
    return ssa_ir_owned(arena, f, 1, sizeof(*f)) ||
        ssa_ir_owned(arena, f->op, f->instruction_count, 1) ||
        ssa_ir_owned(arena, f->type, f->instruction_count, 1) ||
        ssa_ir_owned(arena, f->flags, f->instruction_count, 1) ||
        ssa_ir_owned(arena, f->alignment_log2, f->instruction_count, 1) ||
        ssa_ir_owned(arena, f->a, f->instruction_count, 4) ||
        ssa_ir_owned(arena, f->b, f->instruction_count, 4) ||
        ssa_ir_owned(arena, f->c, f->instruction_count, 4) ||
        ssa_ir_owned(arena, f->block_offsets, (uint64_t)f->block_count + 1, 4) ||
        ssa_ir_owned(arena, f->extra, f->extra_count, 4) ||
        ssa_ir_owned(arena, f->constants, f->constant_count, sizeof(IrConstant)) ||
        ssa_ir_owned(arena, f->vector_constants, f->vector_constant_count, sizeof(IrSimdValue)) ||
        ssa_ir_owned(arena, f->rows, f->row_count, sizeof(Tier0Operation)) ||
        ssa_ir_owned(arena, f->asm_bodies, f->asm_body_count, sizeof(IrAsmBody)) ||
        ssa_ir_owned(arena, f->slots, f->slot_count, sizeof(IrSlot)) ||
        ssa_ir_owned(arena, f->addresses, f->address_count, sizeof(IrAddress)) ||
        ssa_ir_owned(arena, f->calls, f->call_count, sizeof(IrCall)) ||
        ssa_ir_owned(arena, f->call_types, f->call_type_count, 1) ||
        ssa_ir_owned(arena, f->parameter_types, f->parameter_count, 1) ||
        ssa_ir_owned(arena, f->labels, f->label_count, 4) ||
        ssa_ir_owned(arena, f->abi_calls, f->abi_call_count, sizeof(IrAbiCall)) ||
        ssa_ir_owned(arena, f->passed, f->passed_count, sizeof(IrPassed)) ||
        (f->debug != NULL && (ssa_ir_owned(arena, f->debug, 1, sizeof(IrDebugInfo)) ||
                             ssa_ir_owned(arena, f->debug->origins, f->instruction_count, sizeof(uint32_t)) ||
                             ssa_ir_owned(arena, f->debug->locals, f->slot_count, sizeof(uint32_t)) ||
                             ssa_ir_owned(arena, f->debug->scalars, f->debug->scalar_count, sizeof(IrDebugScalar)) ||
                             ssa_ir_owned(arena, f->debug->bindings, f->debug->binding_count, sizeof(IrDebugBinding)) ||
                             ssa_ir_owned(arena, f->debug->regions, f->debug->region_count, sizeof(IrDebugRegion)) ||
                             ssa_ir_owned(arena, f->debug->binding_flags, f->debug->binding_flags != NULL ? f->debug->local_count : 0, 1)));
}

static IrError ssa_ir_error(SsaError error)
{
    IrError result = IR_OK;
    if (error == SSA_ERROR_MEMORY)
    {
        result = IR_ERROR_MEMORY;
    }
    else if (error == SSA_ERROR_LIMIT)
    {
        result = IR_ERROR_LIMIT;
    }
    else if (error != SSA_OK)
    {
        result = IR_ERROR_STRUCTURE;
    }
    return result;
}

// Boundary uses collected while ordinary operands are first decoded. For a
// phi, use_block is the incoming predecessor and the row belongs to the join.
typedef struct SsaIrCrossUse SsaIrCrossUse;
struct SsaIrCrossUse
{
    uint32_t row;
    uint32_t position;
    uint32_t origin;
    uint32_t use_block;
};

typedef struct SsaIrUseChunk SsaIrUseChunk;
struct SsaIrUseChunk
{
    struct SsaIrUseChunk* next;
    uint32_t count;
    SsaIrCrossUse uses[128];
};

typedef struct SsaIrCrossUses SsaIrCrossUses;
struct SsaIrCrossUses
{
    SsaIrUseChunk* first;
    SsaIrUseChunk* last;
};

static bool ssa_ir_append_cross_use(SsaIrCrossUses* ledger, Arena* scratch, SsaIrCrossUse use)
{
    SsaIrUseChunk* chunk = ledger->last;
    if (chunk == NULL || chunk->count == BUSTER_ARRAY_LENGTH(chunk->uses))
    {
        chunk = BUSTER_ARENA_PUSH_ARRAY(scratch, SsaIrUseChunk, 1);
        if (chunk != NULL)
        {
            chunk->next = NULL;
            chunk->count = 0;
            if (ledger->last != NULL)
            {
                ledger->last->next = chunk;
            }
            else
            {
                ledger->first = chunk;
            }
            ledger->last = chunk;
        }
    }
    if (chunk != NULL)
    {
        chunk->uses[chunk->count++] = use;
    }
    return chunk != NULL;
}

static IrCheck ssa_ir_check_cross_uses(SsaIrWork* work, const SsaIrCrossUses* ledger)
{
    IrCheck check = ir_check(IR_OK, BUSTER_IR_NONE, 0);
    const uint8_t* reachable = work->work.result.reachable;
    for (const SsaIrUseChunk* chunk = ledger->first; check.error == IR_OK && chunk != NULL; chunk = chunk->next)
    {
        for (uint32_t n = 0; check.error == IR_OK && n < chunk->count; ++n)
        {
            const SsaIrCrossUse use = chunk->uses[n];
            if (reachable[work->cfg.instruction_blocks[use.row]] && reachable[use.use_block] &&
                !ssa_dominates(&work->work, use.origin, use.use_block))
            {
                check = ir_check(IR_ERROR_DOMINANCE, use.row, use.position);
            }
        }
    }
    return check;
}

// A stack address may have several definitions, and a later use may escape an address first used by a load.
// Classify every use before exposing any READ/WRITE to SSA; an indirect, volatile or differently typed access excludes
// the whole slot, unless the slot is an untyped temporary whose accesses so far agree on one scalar type, which the
// first access adopts. No alias inference is needed: an address used through COPY, ADDRESS, a phi or a call stays
// memory.
static IrError ssa_ir_classify(SsaIrWork* work, SsaIrCrossUses* ledger)
{
    const IrFunction* f = work->input;
    const uint32_t local_count = f->block_count == 0 ? 0 : f->slot_count;
    IrError error = (uint64_t)f->instruction_count + local_count < BUSTER_SSA_NONE ? IR_OK : IR_ERROR_LIMIT;
    if (error == IR_OK)
    {
        work->kinds = ssa_allocate(work->scratch, f->instruction_count, 1);
        work->locals = ssa_allocate(work->scratch, f->instruction_count, 4);
        work->operands = ssa_allocate(work->scratch, f->instruction_count, 4);
        work->local_types = ssa_allocate(work->scratch, local_count, 1);
        work->local_flags = ssa_allocate(work->scratch, local_count, 1);
        if (work->kinds == 0 || work->locals == 0 || work->operands == 0 || work->local_types == 0 || work->local_flags == 0)
        {
            error = IR_ERROR_MEMORY;
        }
    }
    if (error == IR_OK)
    {
        memset(work->kinds, BUSTER_SSA_VALUE, f->instruction_count);
        memset(work->locals, 0xff, (uint64_t)f->instruction_count * 4);
        memset(work->operands, 0xff, (uint64_t)f->instruction_count * 4);
        for (uint32_t slot = 0; slot < local_count; slot += 1)
        {
            const IrSlot local = f->slots[slot];
            // An untyped temporary (a depth slot) stays VOID until its first access adopts one scalar type; any other
            // untyped slot is an aggregate. A slot the loop leaves VOID is finalized as an aggregate after it, since
            // ssa_prepare refuses VOID standing types.
            const bool temporary = local.type == IR_VOID && (local.flags & BUSTER_IR_SLOT_TEMPORARY) != 0 &&
                                   (local.flags & (BUSTER_IR_SLOT_ADDRESS_TAKEN | BUSTER_IR_SLOT_VOLATILE)) == 0;
            work->local_types[slot] = temporary ? BUSTER_SSA_TYPE_VOID : local.type == IR_VOID ? BUSTER_SSA_TYPE_AGGREGATE : local.type;
            work->local_flags[slot] = !temporary && (local.type == IR_VOID || (local.flags & (BUSTER_IR_SLOT_ADDRESS_TAKEN | BUSTER_IR_SLOT_VOLATILE)) != 0) ? BUSTER_SSA_LOCAL_ADDRESS_TAKEN : 0;
        }
        for (uint32_t i = 0; error == IR_OK && i < f->instruction_count; i += 1)
        {
            const uint64_t count = ir_operand_count(f, i);
            for (uint32_t p = 0; error == IR_OK && p < count; p += 1)
            {
                const IrOperand operand = ir_operand(f, i, p, work->cfg.instruction_blocks[i]);
                if (BUSTER_TIER1_PRIVATE_VALUES && ledger != NULL)
                {
                    const uint32_t origin = work->cfg.instruction_blocks[operand.value];
                    if (origin != operand.block && !ssa_ir_append_cross_use(ledger, work->scratch, (SsaIrCrossUse){ .row = i, .position = operand.position, .origin = origin, .use_block = operand.block }))
                    {
                        error = IR_ERROR_MEMORY;
                    }
                }
                if (f->op[operand.value] == IR_STACK_ADDR)
                {
                    const uint32_t slot = f->a[operand.value];
                    const bool load = f->op[i] == IR_LOAD && operand.position == 0;
                    const bool store = f->op[i] == IR_STORE && operand.position == 0;
                    if (work->local_types[slot] == BUSTER_SSA_TYPE_VOID)
                    {
                        const uint8_t access = load ? f->type[i] : store ? f->type[f->b[i]] : (uint8_t)IR_VOID;
                        if ((load || store) && (f->flags[i] & BUSTER_IR_OBSERVABLE) == 0 && access != BUSTER_SSA_TYPE_VOID && access < BUSTER_SSA_TYPE_AGGREGATE)
                        {
                            work->local_types[slot] = access;
                        }
                        else
                        {
                            work->local_types[slot] = BUSTER_SSA_TYPE_AGGREGATE;
                            work->local_flags[slot] |= BUSTER_SSA_LOCAL_ADDRESS_TAKEN;
                        }
                    }
                    const bool agreed_load = load && f->type[i] == work->local_types[slot];
                    const bool agreed_store = store && f->type[f->b[i]] == work->local_types[slot];
                    if ((!agreed_load && !agreed_store) || (f->flags[i] & BUSTER_IR_OBSERVABLE) != 0)
                    {
                        work->local_flags[slot] |= BUSTER_SSA_LOCAL_ADDRESS_TAKEN;
                    }
                }
            }
        }
        for (uint32_t slot = 0; slot < local_count; slot += 1)
        {
            if (work->local_types[slot] == BUSTER_SSA_TYPE_VOID)
            {
                work->local_types[slot] = BUSTER_SSA_TYPE_AGGREGATE;
            }
        }
        work->source = (SsaInput){
            .block_count = f->block_count,
            .instruction_count = f->instruction_count,
            .local_count = local_count,
            .edge_count = work->cfg.edge_count,
            .block_offsets = f->block_offsets,
            .successor_offsets = work->cfg.successor_offsets,
            .successors = work->cfg.successors,
            .kinds = work->kinds,
            .types = f->type,
            .locals = work->locals,
            .operands = work->operands,
            .local_types = work->local_types,
            .local_flags = work->local_flags,
        };
    }
    return error;
}

static IrCheck ssa_ir_check_dominance(SsaIrWork* work)
{
    const IrFunction* f = work->input;
    IrCheck check = ir_check(IR_OK, BUSTER_IR_NONE, 0);
    for (uint32_t i = 0; check.error == IR_OK && i < f->instruction_count; i += 1)
    {
        const uint32_t block = work->cfg.instruction_blocks[i];
        if (work->work.result.reachable[block] != 0)
        {
            const uint64_t count = ir_operand_count(f, i);
            for (uint32_t p = 0; check.error == IR_OK && p < count; p += 1)
            {
                const IrOperand operand = ir_operand(f, i, p, block);
                // A phi's dead incoming edges disappear with their predecessor blocks. Cross-block uses in dead
                // blocks have no dynamic meaning and need not satisfy reachable-entry dominance.
                if (work->work.result.reachable[operand.block] != 0)
                {
                    const uint32_t origin = work->cfg.instruction_blocks[operand.value];
                    if (!ssa_dominates(&work->work, origin, operand.block))
                    {
                        check = ir_check(IR_ERROR_DOMINANCE, i, operand.position);
                    }
                }
            }
        }
    }
    return check;
}

// A promoted slot's loads read it and its stores write it. Its lifetime's start writes its undef: a block-scope object's
// value is indeterminate each time its block is entered (C17 6.2.4p6), so the value it had before is dead there. Without
// it, a local that a block assigns on some paths only, as Lua's `lua_Number n1` in each of its interpreter's handlers,
// reaches back through the block's entry around every loop that holds it, a phi at each join (#141).
static void ssa_ir_accesses(SsaIrWork* work)
{
    const IrFunction* f = work->input;
    for (uint32_t i = 0; i < f->instruction_count; i += 1)
    {
        if ((f->op[i] == IR_LOAD || f->op[i] == IR_STORE) && f->op[f->a[i]] == IR_STACK_ADDR)
        {
            const uint32_t slot = f->a[f->a[i]];
            if (work->work.result.promoted[slot] != 0)
            {
                work->kinds[i] = f->op[i] == IR_LOAD ? BUSTER_SSA_READ : BUSTER_SSA_WRITE;
                work->locals[i] = slot;
                work->operands[i] = f->op[i] == IR_STORE ? f->b[i] : BUSTER_SSA_NONE;
            }
        }
        else if (f->op[i] == IR_LIFETIME && f->b[i] == 0 && work->work.result.promoted[f->a[i]] != 0)
        {
            work->kinds[i] = BUSTER_SSA_WRITE;
            work->locals[i] = f->a[i];
            work->operands[i] = f->instruction_count + f->a[i];
        }
    }
}

static void ssa_ir_need_undef(SsaIrWork* work, uint32_t value)
{
    if (value >= work->source.instruction_count && value < work->ssa.phi_base)
    {
        work->values[value] = 0;
    }
}

static uint32_t ssa_ir_value(const SsaIrWork* work, uint32_t value)
{
    const uint32_t replacement = value < work->source.instruction_count ? work->ssa.replacements[value] : value;
    return work->values[replacement];
}

// The constructors discover phis independently: dense-local order on the vector path, first-read order on the
// predecessor-reading path. Publish each block's new phis in local order before assigning instruction IDs (#1395),
// so equivalent construction does not change later allocation or object bytes. The usual already-ordered input
// needs only the check. Otherwise two stable counting passes, by local then block, take linear time and scratch;
// the SSA constructors, reaching-definition equations and cleanup remain independent.
static IrError ssa_ir_order_phis(SsaIrWork* work, uint32_t* block_cursor)
{
    const SsaResult* ssa = &work->ssa;
    bool ordered = true;
    for (uint32_t block = 0; ssa->phi_count > 1 && ordered && block < work->input->block_count; block += 1)
    {
        const uint32_t first = work->phi_offsets[block];
        const uint32_t end = work->phi_offsets[block + 1];
        for (uint32_t p = first; ordered && p < end; p += 1)
        {
            ordered = p == first || ssa->phi_locals[work->phi_indices[p - 1]] < ssa->phi_locals[work->phi_indices[p]];
        }
    }
    IrError error = IR_OK;
    if (!ordered)
    {
        const uint64_t mark = work->scratch->length;
        const uint32_t locals = work->source.local_count;
        uint32_t* local_cursor = ssa_allocate(work->scratch, (uint64_t)locals + 1, sizeof(uint32_t));
        uint32_t* by_local = ssa_allocate(work->scratch, ssa->phi_count, sizeof(uint32_t));
        error = local_cursor != 0 && by_local != 0 ? IR_OK : IR_ERROR_MEMORY;
        if (error == IR_OK)
        {
            memset(local_cursor, 0, ((uint64_t)locals + 1) * sizeof(uint32_t));
            for (uint32_t phi = 0; phi < ssa->phi_count; phi += 1)
            {
                local_cursor[ssa->phi_locals[phi] + 1] += 1;
            }
            for (uint32_t local = 0; local < locals; local += 1)
            {
                local_cursor[local + 1] += local_cursor[local];
            }
            for (uint32_t phi = 0; phi < ssa->phi_count; phi += 1)
            {
                by_local[local_cursor[ssa->phi_locals[phi]]++] = phi;
            }
            memcpy(block_cursor, work->phi_offsets, (uint64_t)work->input->block_count * sizeof(uint32_t));
            for (uint32_t p = 0; p < ssa->phi_count; p += 1)
            {
                const uint32_t phi = by_local[p];
                work->phi_indices[block_cursor[ssa->phi_blocks[phi]]++] = phi;
            }
        }
        arena_pop_to(work->scratch, mark);
    }
    return error;
}

static IrError ssa_ir_layout(SsaIrWork* work)
{
    const IrFunction* f = work->input;
    const SsaResult* ssa = &work->ssa;
    const uint64_t value_count = (uint64_t)ssa->phi_base + ssa->phi_count;
    work->keep = ssa_allocate(work->scratch, f->instruction_count, 1);
    work->blocks = ssa_allocate(work->scratch, f->block_count, 4);
    work->values = ssa_allocate(work->scratch, value_count, 4);
    work->slots = ssa_allocate(work->scratch, f->slot_count, 4);
    work->phi_offsets = ssa_allocate(work->scratch, (uint64_t)f->block_count + 1, 4);
    work->phi_indices = ssa_allocate(work->scratch, ssa->phi_count, 4);
    uint32_t* cursor = ssa_allocate(work->scratch, f->block_count, 4);
    IrError error = work->keep != 0 && work->blocks != 0 && work->values != 0 && work->slots != 0 && work->phi_offsets != 0 && work->phi_indices != 0 && cursor != 0 ? IR_OK : IR_ERROR_MEMORY;
    if (error == IR_OK)
    {
        memset(work->keep, 0, f->instruction_count);
        memset(work->blocks, 0xff, (uint64_t)f->block_count * 4);
        memset(work->values, 0xff, value_count * 4);
        memset(work->slots, 0xff, (uint64_t)f->slot_count * 4);
        memset(work->phi_offsets, 0, ((uint64_t)f->block_count + 1) * 4);
        work->sizes = (IrSizes){
            .constant_count = f->constant_count,
            .vector_constant_count = f->vector_constant_count,
            .row_count = f->row_count,
            .asm_body_count = f->asm_body_count,
            .address_count = f->address_count,
            .call_type_count = f->call_type_count,
            .parameter_count = f->parameter_count,
            .label_count = f->label_count,
            .abi_call_count = f->abi_call_count,
            .passed_count = f->passed_count,
        };
        for (uint32_t slot = 0; slot < f->slot_count; slot += 1)
        {
            if (slot >= work->source.local_count || ssa->promoted[slot] == 0)
            {
                work->slots[slot] = (uint32_t)work->sizes.slot_count++;
            }
        }
        for (uint32_t phi = 0; phi < ssa->phi_count; phi += 1)
        {
            work->phi_offsets[ssa->phi_blocks[phi] + 1] += 1;
        }
        for (uint32_t block = 0; block < f->block_count; block += 1)
        {
            work->phi_offsets[block + 1] += work->phi_offsets[block];
            cursor[block] = work->phi_offsets[block];
        }
        for (uint32_t phi = 0; phi < ssa->phi_count; phi += 1)
        {
            work->phi_indices[cursor[ssa->phi_blocks[phi]]++] = phi;
            work->sizes.extra_count += (uint64_t)(ssa->phi_offsets[phi + 1] - ssa->phi_offsets[phi]) * 2;
        }
        error = ssa_ir_order_phis(work, cursor);
    }
    if (error == IR_OK)
    {
        for (uint32_t operand = 0; operand < ssa->operand_count; operand += 1)
        {
            ssa_ir_need_undef(work, ssa->phi_operands[operand]);
        }
        for (uint32_t i = 0; i < f->instruction_count; i += 1)
        {
            const uint32_t block = work->cfg.instruction_blocks[i];
            const bool access = work->kinds[i] == BUSTER_SSA_READ || work->kinds[i] == BUSTER_SSA_WRITE;
            // A promoted slot's address and its lifetime markers go with it.
            const bool address = (f->op[i] == IR_STACK_ADDR || f->op[i] == IR_LIFETIME) && ssa->promoted[f->a[i]] != 0;
            if (ssa->reachable[block] != 0 && !access && !address)
            {
                work->keep[i] = 1;
                const uint64_t count = ir_operand_count(f, i);
                for (uint32_t p = 0; p < count; p += 1)
                {
                    const IrOperand operand = ir_operand(f, i, p, block);
                    if (ssa->reachable[operand.block] != 0)
                    {
                        ssa_ir_need_undef(work, ssa->replacements[operand.value]);
                        if (f->op[i] == IR_PHI)
                        {
                            work->sizes.extra_count += 2;
                        }
                    }
                }
                if (f->op[i] == IR_CALL || f->op[i] == IR_CALL_INDIRECT)
                {
                    work->sizes.call_count += 1;
                    work->sizes.extra_count += f->calls[f->b[i]].argument_count;
                }
                else if (f->op[i] == IR_SWITCH)
                {
                    work->sizes.extra_count += (uint64_t)f->c[i] * 2 + 1;
                }
                else if (f->op[i] == IR_BR_INDIRECT && f->b[i] != BUSTER_IR_NONE)
                {
                    work->sizes.extra_count += f->c[i];
                }
                else if (ir_extra_value_count(f, i) != 0)
                {
                    work->sizes.extra_count += ir_extra_value_count(f, i);
                }
            }
        }
        for (uint32_t block = 0; block < f->block_count; block += 1)
        {
            if (ssa->reachable[block] != 0)
            {
                work->blocks[block] = (uint32_t)work->sizes.block_count++;
                for (uint32_t p = work->phi_offsets[block]; p < work->phi_offsets[block + 1]; p += 1)
                {
                    const uint32_t phi = work->phi_indices[p];
                    work->values[ssa->phi_base + phi] = (uint32_t)work->sizes.instruction_count++;
                }
                if (block == 0)
                {
                    for (uint32_t slot = 0; slot < work->source.local_count; slot += 1)
                    {
                        const uint32_t undefined = f->instruction_count + slot;
                        if (work->values[undefined] != BUSTER_IR_NONE)
                        {
                            work->values[undefined] = (uint32_t)work->sizes.instruction_count++;
                        }
                    }
                }
                for (uint32_t i = f->block_offsets[block]; i < f->block_offsets[block + 1]; i += 1)
                {
                    if (work->keep[i] != 0)
                    {
                        work->values[i] = (uint32_t)work->sizes.instruction_count++;
                    }
                }
            }
        }
        if (work->sizes.instruction_count > UINT32_MAX || work->sizes.extra_count > UINT32_MAX)
        {
            error = IR_ERROR_LIMIT;
        }
    }
    return error;
}

static void ssa_ir_copy_metadata(const SsaIrWork* work, IrFunction* f)
{
    const IrFunction* input = work->input;
    f->result_type = input->result_type;
    f->symbol_count = input->symbol_count;
    if (input->constant_count != 0)
    {
        memcpy(f->constants, input->constants, (uint64_t)input->constant_count * sizeof(IrConstant));
    }
    // A vector constant's payload (#141), which its IR_VCONST indexes as before.
    if (input->vector_constant_count != 0)
    {
        memcpy(f->vector_constants, input->vector_constants, (uint64_t)input->vector_constant_count * sizeof(IrSimdValue));
    }
    // The machine rows (#141), which its row calls index as before.
    if (input->row_count != 0)
    {
        memcpy(f->rows, input->rows, (uint64_t)input->row_count * sizeof(Tier0Operation));
    }
    // The asm bodies (#1839), which its body calls index as before.
    if (input->asm_body_count != 0)
    {
        memcpy(f->asm_bodies, input->asm_bodies, (uint64_t)input->asm_body_count * sizeof(IrAsmBody));
    }
    if (input->address_count != 0)
    {
        memcpy(f->addresses, input->addresses, (uint64_t)input->address_count * sizeof(IrAddress));
    }
    if (input->call_type_count != 0)
    {
        memcpy(f->call_types, input->call_types, input->call_type_count);
    }
    if (input->parameter_count != 0)
    {
        memcpy(f->parameter_types, input->parameter_types, input->parameter_count);
    }
    // The ABI records and the incoming frame as they were: each call keeps its index into them. A label whose block
    // is removed (no reachable br_indirect can go there) keeps no block.
    if (input->abi_call_count != 0)
    {
        memcpy(f->abi_calls, input->abi_calls, (uint64_t)input->abi_call_count * sizeof(IrAbiCall));
    }
    if (input->passed_count != 0)
    {
        memcpy(f->passed, input->passed, (uint64_t)input->passed_count * sizeof(IrPassed));
    }
    for (uint32_t label = 0; label < input->label_count; label += 1)
    {
        f->labels[label] = input->labels[label] == BUSTER_IR_NONE ? BUSTER_IR_NONE : work->blocks[input->labels[label]];
    }
    f->parameter_passed = input->parameter_passed;
    f->result_size = input->result_size;
    f->result_abi = input->result_abi;
    f->variadic = input->variadic;
    f->incoming = input->incoming;
    for (uint32_t slot = 0; slot < input->slot_count; slot += 1)
    {
        if (work->slots[slot] != BUSTER_IR_NONE)
        {
            f->slots[work->slots[slot]] = input->slots[slot];
        }
    }
}

static void ssa_ir_fill(const SsaIrWork* work, IrFunction* f)
{
    const IrFunction* input = work->input;
    const SsaResult* ssa = &work->ssa;
    uint32_t extra = 0;
    uint32_t calls = 0;
    uint32_t instruction = 0;
    ssa_ir_copy_metadata(work, f);
    for (uint32_t block = 0; block < input->block_count; block += 1)
    {
        if (ssa->reachable[block] != 0)
        {
            f->block_offsets[work->blocks[block]] = instruction;
            for (uint32_t p = work->phi_offsets[block]; p < work->phi_offsets[block + 1]; p += 1)
            {
                const uint32_t phi = work->phi_indices[p];
                const uint32_t begin = ssa->phi_offsets[phi];
                const uint32_t count = ssa->phi_offsets[phi + 1] - begin;
                f->op[instruction] = IR_PHI;
                f->type[instruction] = work->local_types[ssa->phi_locals[phi]];
                f->a[instruction] = extra;
                f->b[instruction] = count;
                for (uint32_t incoming = 0; incoming < count; incoming += 1)
                {
                    const uint32_t predecessor = ssa->predecessors[ssa->predecessor_offsets[block] + incoming];
                    f->extra[extra++] = work->blocks[predecessor];
                    f->extra[extra++] = ssa_ir_value(work, ssa->phi_operands[begin + incoming]);
                }
                instruction += 1;
            }
            if (block == 0)
            {
                for (uint32_t slot = 0; slot < work->source.local_count; slot += 1)
                {
                    if (work->values[input->instruction_count + slot] != BUSTER_IR_NONE)
                    {
                        f->op[instruction] = IR_UNDEF;
                        f->type[instruction] = work->local_types[slot];
                        instruction += 1;
                    }
                }
            }
            for (uint32_t i = input->block_offsets[block]; i < input->block_offsets[block + 1]; i += 1)
            {
                if (work->keep[i] != 0)
                {
                    const uint32_t op = input->op[i];
                    f->op[instruction] = (uint8_t)op;
                    f->type[instruction] = input->type[i];
                    f->flags[instruction] = input->flags[i];
                    f->alignment_log2[instruction] = input->alignment_log2[i];
                    f->a[instruction] = input->a[i];
                    f->b[instruction] = input->b[i];
                    f->c[instruction] = input->c[i];
                    const uint32_t mask = ir_value_mask(input, i);
                    if ((mask & 1) != 0)
                    {
                        f->a[instruction] = ssa_ir_value(work, input->a[i]);
                    }
                    if ((mask & 2) != 0)
                    {
                        f->b[instruction] = ssa_ir_value(work, input->b[i]);
                    }
                    if ((mask & 4) != 0)
                    {
                        f->c[instruction] = ssa_ir_value(work, input->c[i]);
                    }
                    if (op == IR_STACK_ADDR || op == IR_LIFETIME)
                    {
                        f->a[instruction] = work->slots[input->a[i]];
                    }
                    else if (ir_extra_value_count(input, i) != 0)
                    {
                        // A ternary intrinsic's third operand, or a scatter's stored vector and mask (#1840), in the extra array.
                        f->c[instruction] = ir_intrinsic_ternary_c(input->c[i], extra);
                        for (uint32_t k = 0, extra_values = ir_extra_value_count(input, i); k < extra_values; k += 1)
                        {
                            f->extra[extra++] = ssa_ir_value(work, ir_extra_value(input, i, k));
                        }
                    }
                    else if (op == IR_CALL || op == IR_CALL_INDIRECT)
                    {
                        const IrCall call = input->calls[input->b[i]];
                        f->b[instruction] = calls;
                        f->calls[calls] = call;
                        f->calls[calls].argument_first = extra;
                        calls += 1;
                        for (uint32_t p = 0; p < call.argument_count; p += 1)
                        {
                            f->extra[extra++] = ssa_ir_value(work, input->extra[call.argument_first + p]);
                        }
                    }
                    else if (op == IR_PHI)
                    {
                        f->a[instruction] = extra;
                        f->b[instruction] = 0;
                        for (uint32_t p = 0; p < input->b[i]; p += 1)
                        {
                            const uint32_t predecessor = input->extra[input->a[i] + p * 2];
                            if (ssa->reachable[predecessor] != 0)
                            {
                                f->extra[extra++] = work->blocks[predecessor];
                                f->extra[extra++] = ssa_ir_value(work, input->extra[input->a[i] + p * 2 + 1]);
                                f->b[instruction] += 1;
                            }
                        }
                    }
                    else if (op == IR_BR)
                    {
                        f->a[instruction] = work->blocks[input->a[i]];
                    }
                    else if (op == IR_CBR)
                    {
                        f->b[instruction] = work->blocks[input->b[i]];
                        f->c[instruction] = work->blocks[input->c[i]];
                    }
                    else if (op == IR_SWITCH)
                    {
                        f->b[instruction] = extra;
                        f->extra[extra++] = work->blocks[input->extra[input->b[i]]];
                        for (uint32_t p = 0; p < input->c[i]; p += 1)
                        {
                            f->extra[extra++] = input->extra[input->b[i] + p * 2 + 1];
                            f->extra[extra++] = work->blocks[input->extra[input->b[i] + p * 2 + 2]];
                        }
                    }
                    else if (op == IR_BR_INDIRECT && input->b[i] != BUSTER_IR_NONE)
                    {
                        // Its labels' list, label indices, which promotion keeps.
                        f->b[instruction] = extra;
                        for (uint32_t p = 0; p < input->c[i]; p += 1)
                        {
                            f->extra[extra++] = input->extra[input->b[i] + p];
                        }
                    }
                    instruction += 1;
                }
            }
        }
    }
    f->block_offsets[f->block_count] = instruction;
}

// The promoted function's full verification, with promotion's dominance (#1379). With `graph`, its CFG is kept in `arena`
// (ir_verify_retained) for the passes after promotion to borrow.
static IrCheck ssa_ir_verify_output(const SsaIrWork* work, const IrFunction* f, Arena* arena, IrCfg* graph)
{
    uint32_t* enter = ssa_allocate(work->scratch, f->block_count, 4);
    uint32_t* leave = ssa_allocate(work->scratch, f->block_count, 4);
    IrCheck check = ir_check(enter != 0 && leave != 0 ? IR_OK : IR_ERROR_MEMORY, BUSTER_IR_NONE, 0);
    if (check.error == IR_OK)
    {
        for (uint32_t block = 0; block < work->input->block_count; block += 1)
        {
            if (work->blocks[block] != BUSTER_IR_NONE)
            {
                enter[work->blocks[block]] = work->work.dominators.preorder[block];
                leave[work->blocks[block]] = work->work.dominators.subtree_end[block];
            }
        }
        const IrDominance dominance = {
            .enter = enter,
            .leave = leave,
            .block_count = f->block_count,
        };
        check = graph != 0 ? ir_verify_retained(f, arena, work->scratch, &dominance, graph) : ir_verify(f, work->scratch, &dominance);
    }
    return check;
}

// A real local read witnesses its exact reaching value, including an already semantic phi, without adding a read
// or keeping a phi alive for debugging. Undef is not a wildcard: if any incoming path is indeterminate, a phi cannot
// describe an initialized source value. Propagate that fact through phi users with a sparse reverse edge list.
static IrError ssa_ir_debug_regions(SsaIrWork* work, IrFunction* output)
{
    const IrFunction* input = work->input;
    IrError error = IR_OK;
    if (output->debug != NULL && output->debug->region_count != 0)
    {
        const uint64_t mark = work->scratch->length;
        uint64_t edges = 0;
        for (uint32_t node = 0; node < output->instruction_count; node += 1)
        {
            edges += output->op[node] == IR_PHI ? output->b[node] : 0;
        }
        bool ok = edges <= UINT32_MAX;
        uint32_t* offsets = ir_allocate(work->scratch, (uint64_t)output->instruction_count + 1, 4, &ok);
        uint32_t* cursors = ir_allocate(work->scratch, output->instruction_count, 4, &ok);
        uint32_t* users = ir_allocate(work->scratch, edges, 4, &ok);
        uint32_t* queue = ir_allocate(work->scratch, output->instruction_count, 4, &ok);
        uint8_t* unavailable = ir_allocate(work->scratch, output->instruction_count, 1, &ok);
        if (ok)
        {
            uint32_t count = 0;
            for (uint32_t node = 0; node < output->instruction_count; node += 1)
            {
                if (output->op[node] == IR_UNDEF)
                {
                    unavailable[node] = 1;
                    queue[count++] = node;
                }
                for (uint32_t p = 0; output->op[node] == IR_PHI && p < output->b[node]; p += 1)
                {
                    offsets[output->extra[output->a[node] + p * 2 + 1] + 1] += 1;
                }
            }
            for (uint32_t node = 0; node < output->instruction_count; node += 1)
            {
                offsets[node + 1] += offsets[node];
                cursors[node] = offsets[node];
            }
            for (uint32_t node = 0; node < output->instruction_count; node += 1)
            {
                for (uint32_t p = 0; output->op[node] == IR_PHI && p < output->b[node]; p += 1)
                {
                    users[cursors[output->extra[output->a[node] + p * 2 + 1]]++] = node;
                }
            }
            for (uint32_t at = 0; at < count; at += 1)
            {
                const uint32_t value = queue[at];
                for (uint32_t p = offsets[value]; p < offsets[value + 1]; p += 1)
                {
                    const uint32_t user = users[p];
                    if (!unavailable[user])
                    {
                        unavailable[user] = 1;
                        queue[count++] = user;
                    }
                }
            }
            for (uint32_t k = 0; k < output->debug->region_count; k += 1)
            {
                const IrDebugRegion original = input->debug->regions[k];
                IrDebugRegion* region = output->debug->regions + k;
                if (original.kind == IR_DEBUG_BIND_VALUE && region->block != BUSTER_IR_NONE)
                {
                    region->value = ssa_ir_value(work, original.value);
                    // A direct read of this local needs promotion's reaching-definition witness. A load from a
                    // different escaped object can still be an ordinary RHS snapshot assigned to a private local.
                    if (input->op[original.value] == IR_LOAD && input->op[input->a[original.value]] == IR_STACK_ADDR)
                    {
                        const uint32_t slot = input->a[input->a[original.value]];
                        if (input->debug->locals[slot] == original.local && !work->ssa.promoted[slot])
                        {
                            region->value = BUSTER_IR_NONE;
                        }
                    }
                    if (region->value != BUSTER_IR_NONE && unavailable[region->value])
                    {
                        region->value = BUSTER_IR_NONE;
                    }
                    region->kind = region->value == BUSTER_IR_NONE ? IR_DEBUG_BIND_UNAVAILABLE : IR_DEBUG_BIND_VALUE;
                }
            }
        }
        else
        {
            error = edges > UINT32_MAX ? IR_ERROR_LIMIT : IR_ERROR_MEMORY;
        }
        arena_pop_to(work->scratch, mark);
    }
    return error;
}

#include "ssa_ir_private.c"

// `input_verified`: the caller's input is a function a full verification has passed since its last change (the
// lowering's or GVN's result, #1379), whose verification promotion then doesn't repeat; every other caller's is verified.
// With `graph`, the output's verification keeps its CFG in `output`, after the function (ssa_ir_verify_output). Without
// `check_output` (#1379: a release --tier1 compile's, whose optimizer checks its own result before selection), the output
// isn't verified; `graph` is then its CFG as ir_cfg_validated builds it, unchecked.
static IrCheck ssa_ir_promote_path(const IrFunction* input, Arena* output, Arena* scratch, IrFunction* result, SsaCheck* verified, bool input_verified, IrCfg* graph,
                                   bool check_output)
{
    SsaIrCrossUses uses = { 0 };
    bool dense = false;
    const uint64_t output_length = output == 0 ? 0 : output->length;
    const uint64_t scratch_length = scratch == 0 ? 0 : scratch->length;
    IrCheck check = ir_check(IR_OK, BUSTER_IR_NONE, 0);
    if (input == 0 || result == 0 || input == result || output == scratch || !ssa_ir_arena_valid(output) || !ssa_ir_arena_valid(scratch))
    {
        check.error = IR_ERROR_STRUCTURE;
    }
    if (check.error == IR_OK && (ssa_ir_overlap(output->base, output->capacity, scratch->base, scratch->capacity) || ssa_ir_conflict(input, output) || ssa_ir_conflict(input, scratch)))
    {
        check.error = IR_ERROR_STRUCTURE;
    }
    SsaIrWork work = {
        .input = input,
        .scratch = scratch,
    };
    IrFunction candidate = { 0 };
    // Promotion needs this exact CFG for classification and dominance. A new input (for example after
    // inlining) retains the graph from its first verification. A verified input only needs the graph.
    if (check.error == IR_OK)
    {
        check = input_verified ? ir_check(ir_cfg_validated(input, scratch, scratch, &work.cfg), BUSTER_IR_NONE, 0) :
                                 ir_prepare_cfg(input, scratch, output, &work.cfg, BUSTER_TIER1_PRIVATE_VALUES != 0);
    }
    const bool order_deferred = !BUSTER_TIER1_PRIVATE_VALUES && !input_verified && check.error == IR_OK;
    if (check.error == IR_OK && input->block_count != 0 && work.cfg.predecessor_offsets[1] != 0)
    {
        check = ir_check(IR_ERROR_STRUCTURE, input->block_offsets[0], 0);
    }
    if (check.error == IR_OK)
    {
        check.error = ssa_ir_classify(&work, BUSTER_TIER1_PRIVATE_VALUES ? &uses : NULL);
    }
    if (check.error == IR_OK)
    {
        // Bound the complete dense workspace; above that cap use the bounded predecessor reader.
        dense = !BUSTER_TIER1_PRIVATE_VALUES && ssa_dense_fits(&work.source);
        // Eligibility is complete, but kinds are still VALUE: check every real use with this dominance tree before
        // exposing READ/WRITE. Input row validation established the operand types and bounds.
        check.error = ssa_ir_error(ssa_prepare_path(&work.work, &work.source, scratch, dense));
    }
    if (!BUSTER_TIER1_PRIVATE_VALUES && (order_deferred || check.error == IR_OK))
    {
        // The tree comes from the structurally checked CFG. Check source order and dominance in the
        // same operand walk. Promotion admits dead predecessors, so retry in its original diagnostic
        // order if the stronger tree proof fails or preparation reported an earlier error.
        const IrDominance tree = {
            .block_count = input->block_count,
            .enter = work.work.dominators.preorder,
            .leave = work.work.dominators.subtree_end,
        };
        if (check.error != IR_OK || ir_check_dominance(input, &work.cfg, &tree, scratch).error != IR_OK)
        {
            const IrCheck local = order_deferred ? ir_check_dominance(input, &work.cfg, NULL, NULL) : ir_check(IR_OK, BUSTER_IR_NONE, 0);
            if (local.error != IR_OK)
            {
                check = local;
            }
            else if (check.error == IR_OK)
            {
                check = ssa_ir_check_dominance(&work);
            }
        }
    }
    else if (check.error == IR_OK)
    {
        check = ssa_ir_check_cross_uses(&work, &uses);
    }
    if (check.error == IR_OK)
    {
        ssa_ir_accesses(&work);
    }
    if (check.error == IR_OK)
    {
        if (BUSTER_TIER1_PRIVATE_VALUES)
        {
            check.error = ssa_ir_error(ssa_ir_construct_frontier(&work.work));
        }
        else
        {
            check.error = ssa_ir_error(dense ? ssa_construct_dense(&work.work, BUSTER_SSA_FRONTIER_PAIRS, BUSTER_SSA_ROW_GROUP_BYTES) : ssa_construct_bounded(&work.work));
        }
    }
    if (check.error == IR_OK)
    {
        check.error = ssa_ir_error(ssa_simplify(&work.work));
    }
    if (check.error == IR_OK)
    {
        // The private emitter only appends; its result may safely share scratch with completed construction work.
        // Nothing temporary is placed in the caller's output arena.
        check.error = ssa_ir_error(ssa_emit(&work.work, scratch, &work.ssa));
    }
    if (check.error == IR_OK && verified != 0)
    {
        // The core's result is the IR's phis and replacements one for one (ssa_ir_fill), so its checks are the output's.
        *verified = ssa_verify(&work.source, &work.ssa, scratch);
        if (verified->error != SSA_OK)
        {
            check = ir_check(verified->error == SSA_ERROR_MEMORY ? IR_ERROR_MEMORY : IR_ERROR_PHI, verified->instruction, 0);
        }
    }
    if (check.error == IR_OK)
    {
        check.error = ssa_ir_layout(&work);
    }
    if (check.error == IR_OK)
    {
        check.error = ir_create(output, &work.sizes, &candidate);
    }
    if (check.error == IR_OK && !ir_debug_create(output, &candidate, input->debug))
    {
        check.error = IR_ERROR_MEMORY;
    }
    if (check.error == IR_OK)
    {
        ssa_ir_fill(&work, &candidate);
        // Promoted loads/stores and newly synthesized phis have no instruction origin. Only an original instruction
        // retained by the constructor keeps one; surviving storage slots follow the constructor's exact compaction.
        ir_debug_remap(input, &candidate, work.values, work.slots, work.blocks);
        for (uint32_t k = 0; candidate.debug != NULL && k < candidate.debug->binding_count; k += 1)
        {
            const IrDebugBinding original = input->debug->bindings[k];
            IrDebugBinding* binding = candidate.debug->bindings + k;
            binding->anchor = original.anchor != BUSTER_IR_NONE ? ssa_ir_value(&work, original.anchor) : BUSTER_IR_NONE;
            if (binding->anchor != BUSTER_IR_NONE && candidate.op[binding->anchor] == IR_UNDEF)
            {
                binding->anchor = BUSTER_IR_NONE;
            }
            if (original.kind == IR_DEBUG_BIND_VALUE)
            {
                binding->value = ssa_ir_value(&work, original.value);
                if (binding->value != BUSTER_IR_NONE && candidate.op[binding->value] == IR_UNDEF)
                {
                    binding->value = BUSTER_IR_NONE;
                }
                binding->kind = binding->value == BUSTER_IR_NONE ? IR_DEBUG_BIND_UNAVAILABLE : IR_DEBUG_BIND_VALUE;
            }
        }
        check.error = ssa_ir_debug_regions(&work, &candidate);
        if (check.error == IR_OK && check_output)
        {
            check = ssa_ir_verify_output(&work, &candidate, output, graph);
        }
        else if (check.error == IR_OK && graph != 0)
        {
            check.error = ir_cfg_validated(&candidate, output, scratch, graph);
        }
    }
    if (check.error == IR_OK)
    {
        *result = candidate;
    }
    else if (output != 0)
    {
        arena_pop_to(output, output_length);
    }
    if (scratch != 0)
    {
        arena_pop_to(scratch, scratch_length);
    }
    return check;
}

// The phis of `f`, and in `*trivial` how many of them are trivial: of one value but themselves, however many times
// (Braun et al.'s), which a promotion leaves none of among those it makes (#134's tests and benchmark-ir-source's phi
// counts; ir_lower.c makes no phi, so every phi of a function promoted from its IR is the promotion's).
static __attribute__((unused)) uint32_t ssa_ir_phis(const IrFunction* f, uint32_t* trivial)
{
    uint32_t phis = 0;
    for (uint32_t i = 0; i < f->instruction_count; i += 1)
    {
        if (f->op[i] == IR_PHI)
        {
            uint32_t same = BUSTER_IR_NONE;
            bool distinct = false;
            for (uint32_t p = 0; p < f->b[i]; p += 1)
            {
                const uint32_t value = f->extra[f->a[i] + p * 2 + 1];
                if (value != i)
                {
                    distinct |= same != BUSTER_IR_NONE && same != value;
                    same = value;
                }
            }
            phis += 1;
            *trivial += distinct ? 0 : 1;
        }
    }
    return phis;
}

static IrCheck ssa_ir_promote(const IrFunction* input, Arena* output, Arena* scratch, IrFunction* result)
{
    return ssa_ir_promote_path(input, output, scratch, result, 0, false, 0, true);
}

// ssa_ir_promote's, of a function a full verification has passed since its last change (#1379).
static __attribute__((unused)) IrCheck ssa_ir_promote_verified_input(const IrFunction* input, Arena* output, Arena* scratch, IrFunction* result)
{
    return ssa_ir_promote_path(input, output, scratch, result, 0, true, 0, true);
}

// ssa_ir_promote's or ssa_ir_promote_verified_input's (`input_verified`), with the result's CFG in `output` too, which
// the output's verification built: `graph` (or null) is the promoted function's while it is unchanged (#1379). Without
// `check_output` the output isn't verified, and its graph is built unchecked.
static __attribute__((unused)) IrCheck ssa_ir_promote_graph(const IrFunction* input, bool input_verified, Arena* output, Arena* scratch, IrFunction* result, IrCfg* graph,
                                                            bool check_output)
{
    return ssa_ir_promote_path(input, output, scratch, result, 0, input_verified, graph, check_output);
}

static IrCheck ssa_ir_promote_verified(const IrFunction* input, Arena* output, Arena* scratch, IrFunction* result, SsaCheck* verified)
{
    *verified = (SsaCheck){ .error = SSA_OK, .instruction = BUSTER_SSA_NONE };
    return ssa_ir_promote_path(input, output, scratch, result, verified, false, 0, true);
}
