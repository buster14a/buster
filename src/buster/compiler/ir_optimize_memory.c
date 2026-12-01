// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Value numbering with memory (#2718): the optimizer's BUSTER_IR_OPTIMIZE_MEMORY, which ir_optimize.c includes and runs
// after SCCP and the identities and before dead-code removal, on the analyses it already has (CFG, uses, dominators,
// SCCP's constants). A plain load takes the value of an earlier access of the same bytes, the same type and the same
// memory: an earlier load's value, or the value an earlier store stored, where no write of that memory may come between
// on any path from the access to the load. A byte or word load can also take the operand of a zero extension that the
// preceding memory event stored at the same address in this block. The load forwards its value as an identity does:
// its users read the value, and the load is gone.
//
// An access's address is a root value, an optional index value and its scale, and a constant offset, read through the
// copies, conversions between pointers and 64-bit integers, constant additions and IR_ADDRESS nodes that make it
// (ir_memory_address). Its family is (root, index, scale) and its key the family, the offset and the type. A slot's
// addresses take the slot's first IR_STACK_ADDR as their root. Two accesses of one key read and write the same bytes.
// Two keys of one family whose bytes don't meet are apart: a store to one doesn't change the other. Every other pair may
// meet, under -fno-strict-aliasing, but for a private slot: one whose address is used only as loads' and stores'
// addresses and to make those addresses (no call, return, phi, comparison, stored value or other use reaches it), which
// only its own stores write. Such a slot's accesses are of the slot's class; every other access is of general memory,
// which a call, a fence, an atomic or volatile access, a masked, compressing or scattering store, the dynamic stack's
// allocation and release, and a lifetime marker of a slot that isn't private all write. A volatile slot's access (a
// volatile or _Atomic declaration's local, BUSTER_IR_SLOT_VOLATILE) is such a write itself: it happens, and is no load's
// value.
//
// The phases (#2826): one pass over each reachable block's operations, 16 at a time, lists its events (ir_memory_scan);
// a walk from each slot's addresses along their uses finds the private slots (ir_memory_slots); one loop over the
// accesses reads each address's chain of steps to its root, numbers its family and key in open-addressed tables, finds
// the keys whose bytes meet, and writes each event's record (ir_memory_keys). The decision walks the dominator tree in
// preorder, with each key's last access, entered by its value and its class's and its family's write counts there, and an
// undo log that restores the entries and the counts as the walk leaves a subtree (ir_memory_walk). Across a block
// boundary a value survives where no path from the block's immediate dominator to the block may write its class's memory
// (ir_memory_clear). The phases work on what the function has of each kind (its blocks, its events, its accesses, its
// slots' derived values), not on every instruction: the guide's "SIMD: what pays" has their measurement.

#define BUSTER_IR_MEMORY_NONE 0u
#define BUSTER_IR_MEMORY_LOAD 1u
#define BUSTER_IR_MEMORY_STORE 2u
// A write of general memory: a call, a fence, an atomic read/modify/write, a masked, compressing or scattering store,
// the dynamic stack's allocation and release, and an observable (volatile, atomic or segment) load or store.
#define BUSTER_IR_MEMORY_WRITE 3u
#define BUSTER_IR_MEMORY_LIFETIME 4u
#define BUSTER_IR_MEMORY_SLOT 5u

// The kinds by opcode (ir_memory_scan refines an observable load's or store's into a write).
static const uint8_t ir_memory_kinds[BUSTER_IR_OP_TABLE] = {
    [IR_LOAD] = BUSTER_IR_MEMORY_LOAD,
    [IR_STORE] = BUSTER_IR_MEMORY_STORE,
    [IR_CALL] = BUSTER_IR_MEMORY_WRITE,
    [IR_CALL_INDIRECT] = BUSTER_IR_MEMORY_WRITE,
    [IR_FENCE] = BUSTER_IR_MEMORY_WRITE,
    [IR_ATOMIC_RMW] = BUSTER_IR_MEMORY_WRITE,
    [IR_MASKED_STORE] = BUSTER_IR_MEMORY_WRITE,
    [IR_COMPRESS_STORE] = BUSTER_IR_MEMORY_WRITE,
    [IR_SCATTER] = BUSTER_IR_MEMORY_WRITE,
    [IR_ALLOCA] = BUSTER_IR_MEMORY_WRITE,
    [IR_STACK_RESTORE] = BUSTER_IR_MEMORY_WRITE,
    [IR_LIFETIME] = BUSTER_IR_MEMORY_LIFETIME,
    [IR_STACK_ADDR] = BUSTER_IR_MEMORY_SLOT,
};

// An event's flags in the walk.
#define BUSTER_IR_MEMORY_EVENT_LOAD 1u
#define BUSTER_IR_MEMORY_EVENT_STORE 2u
// A write of its class's memory: a write of general memory, a lifetime marker (of its slot's class where private).
#define BUSTER_IR_MEMORY_EVENT_WRITE 4u
// A store of an undef: no load takes its value.
#define BUSTER_IR_MEMORY_EVENT_UNDEF 8u
// A byte or word load just after a plain store of its family and offset in an executable block: the walk tries the rule
// of a wider store's extension on it (ir_memory_narrow).
#define BUSTER_IR_MEMORY_EVENT_NARROW 16u
// A family's keys past this many are checked for overlaps by ir_memory_overlaps's sort rather than one by one as they
// come (ir_memory_keys): a family of a few keys, nearly all of them, takes no sort.
#define BUSTER_IR_MEMORY_FAMILY_SCAN 32u
#define BUSTER_IR_MEMORY_HASH_BASIS UINT64_C(0xcbf29ce484222325)
#define BUSTER_IR_MEMORY_HASH_MULTIPLIER UINT64_C(0x9e3779b97f4a7c15)

typedef struct IrMemoryAddress IrMemoryAddress;
struct IrMemoryAddress
{
    uint32_t root;
    uint32_t index;
    uint32_t scale;
    int64_t offset;
};

// A key's last access in the walk: its value, its class's and its family's write counts after it, and its class
// kind's epoch then; `epoch` UINT32_MAX where no load takes the value (none yet, or an undef's).
typedef struct IrMemoryEntry IrMemoryEntry;
struct IrMemoryEntry
{
    uint32_t value;
    uint32_t class_count;
    uint32_t family_count;
    uint32_t epoch;
};

typedef struct IrMemoryUndo IrMemoryUndo;
struct IrMemoryUndo
{
    // An access's old entry, or BUSTER_IR_NONE for a write/marker. A class other than BUSTER_IR_NONE has one count to
    // subtract; with a key, it is a store and its family's count is subtracted too. Loads only restore the entry.
    uint32_t key;
    uint32_t class;
    IrMemoryEntry entry;
};

typedef struct IrMemoryFrame IrMemoryFrame;
struct IrMemoryFrame
{
    uint32_t block;
    uint32_t child;
    uint32_t mark;
    uint32_t epochs[2];
    bool entered;
    bool restore;
};

// The last non-clear block on a dominator path, including the block itself, for each memory kind. RPO ranks increase
// along that path, so a predecessor's barrier rank above idom[B]'s means B's incoming path may write that memory.
typedef struct IrMemoryBarrier IrMemoryBarrier;
struct IrMemoryBarrier
{
    uint32_t general;
    uint32_t slots;
};

// What the walk reads of an event: an access's key and family (a write's are the spare ones, past the last), its class,
// and its value operand: a store's stored value, which the walk reads through the forwards it has made by then, or a load
// itself.
typedef struct IrMemoryRecord IrMemoryRecord;
struct IrMemoryRecord
{
    uint32_t key;
    uint32_t family;
    uint32_t class;
    uint32_t value;
};

typedef struct IrMemoryWork IrMemoryWork;
struct IrMemoryWork
{
    IrOptimizeWork* ir;
    // The events (the reachable blocks' accesses, writes and lifetime markers) in instruction order, each block's first
    // (event_first[b], block_count + 1 of them), their kinds, records and flags.
    uint32_t* events;
    uint32_t event_count;
    uint32_t* event_first;
    uint8_t* kinds;
    IrMemoryRecord* records;
    uint8_t* flags;
    // A slot's first IR_STACK_ADDR, its addresses' root, 1 for a private slot, and 1 for a volatile one (a volatile or
    // _Atomic declaration's, BUSTER_IR_SLOT_VOLATILE), whose accesses are observable writes.
    uint32_t* slot_first;
    uint32_t* slot_private;
    uint32_t* slot_volatile;
    uint32_t family_count;
    uint32_t key_count;
    // By family: its root, index and scale, its keys and its last key; by key: its family, offset and type, whether
    // another key of its family meets its bytes, and the family's key before it.
    uint32_t* family_roots;
    uint32_t* family_indices;
    uint32_t* family_scales;
    uint32_t* family_keys;
    uint32_t* family_last;
    uint32_t* key_families;
    int64_t* key_offsets;
    uint32_t* key_types;
    uint8_t* key_overlapped;
    uint32_t* key_previous;
    // By block: its writes (bit 0 general memory, bit 1 a private slot's) and its clear entries (bit 0 general, bit 1
    // private: no path from its immediate dominator's end to its start writes that memory).
    uint8_t* dirty;
    uint8_t* clear;
};

// Scratch columns that are written whole before they're read: unlike ir_allocate, not zeroed.
static void* ir_memory_push(Arena* arena, uint64_t count, uint64_t bytes, bool* ok)
{
    void* result = 0;
    if (*ok && count != 0)
    {
        result = arena_push_array(arena, count, bytes, 64);
        *ok = result != 0;
    }
    return result;
}

// The bytes an access of `type` reads or writes.
static uint32_t ir_memory_bytes(uint32_t type)
{
    return ((uint32_t)ir_type_bits[type] + 7) / 8;
}

// Instruction i's kind, refined by its flags (an observable load or store is a write) and types (a conversion of

// The events of the reachable blocks in instruction order, with their kinds, and the reachable IR_STACK_ADDRs: one pass
// over the function's operations, 64 at a time, by the kinds' table, compressed into the lists (`stack_addrs`, its count
// in `stack_addr_count`); `excluded` (a bit per operation, or null where every block is reachable) leaves out the
// unreachable blocks'. An observable load or store is a write. Each chunk's events (`chunk_events`) and the count before
// it (`chunk_first`) give each block's first event: the count before its first operation. The loads and the accesses
// among the events are counted as they go (*loads, *accesses).
static __attribute__((noinline)) void ir_memory_scan(IrMemoryWork* m, const uint64_t* excluded, uint64_t* chunk_events, uint32_t* chunk_first, uint32_t* stack_addrs, uint32_t* stack_addr_count,
                           uint32_t* loads, uint32_t* accesses)
{
    const IrOptimizeWork* work = m->ir;
    const IrFunction* f = work->function;
    const uint32_t n = f->instruction_count;
    const __m512i low = _mm512_loadu_si512(ir_memory_kinds);
    const __m512i high = _mm512_loadu_si512(ir_memory_kinds + 64);
    const __m512i lanes = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    uint32_t count = 0;
    uint32_t slots = 0;
    uint32_t load_count = 0;
    uint32_t access_count = 0;
    for (uint32_t first = 0; first < n; first += 64)
    {
        const uint32_t length = n - first < 64 ? n - first : 64;
        const __mmask64 valid = (length == 64 ? ~UINT64_C(0) : (UINT64_C(1) << length) - 1) & ~(excluded != 0 ? excluded[first / 64] : 0);
        const __m512i op = _mm512_maskz_loadu_epi8(valid, f->op + first);
        __m512i kind = _mm512_permutex2var_epi8(low, op, high);
        const __m512i flags = _mm512_maskz_loadu_epi8(valid, f->flags + first);
        const __mmask64 load = valid & _mm512_cmpeq_epi8_mask(kind, _mm512_set1_epi8(BUSTER_IR_MEMORY_LOAD));
        const __mmask64 access = load | (valid & _mm512_cmpeq_epi8_mask(kind, _mm512_set1_epi8(BUSTER_IR_MEMORY_STORE)));
        const __mmask64 observable = access & _mm512_test_epi8_mask(flags, _mm512_set1_epi8((char)BUSTER_IR_OBSERVABLE));
        kind = _mm512_mask_mov_epi8(kind, observable, _mm512_set1_epi8(BUSTER_IR_MEMORY_WRITE));
        const __mmask64 event = valid & _mm512_cmpge_epu8_mask(kind, _mm512_set1_epi8(BUSTER_IR_MEMORY_LOAD)) & _mm512_cmple_epu8_mask(kind, _mm512_set1_epi8(BUSTER_IR_MEMORY_LIFETIME));
        const __mmask64 slot = valid & _mm512_cmpeq_epi8_mask(kind, _mm512_set1_epi8(BUSTER_IR_MEMORY_SLOT));
        chunk_events[first / 64] = event;
        chunk_first[first / 64] = count;
        _mm512_storeu_si512(m->kinds + count, _mm512_maskz_compress_epi8(event, kind));
        for (uint32_t quarter = 0; quarter < 4; quarter += 1)
        {
            const __mmask16 part = (__mmask16)(event >> (16 * quarter));
            const __mmask16 slot_part = (__mmask16)(slot >> (16 * quarter));
            const __m512i index = _mm512_add_epi32(_mm512_set1_epi32((int)(first + 16 * quarter)), lanes);
            _mm512_storeu_si512(m->events + count, _mm512_maskz_compress_epi32(part, index));
            count += (uint32_t)__builtin_popcount(part);
            _mm512_storeu_si512(stack_addrs + slots, _mm512_maskz_compress_epi32(slot_part, index));
            slots += (uint32_t)__builtin_popcount(slot_part);
        }
        load_count += (uint32_t)__builtin_popcountll(load & ~observable);
        access_count += (uint32_t)__builtin_popcountll(access & ~observable);
    }
    for (uint32_t b = 0; b < f->block_count; b += 1)
    {
        const uint32_t start = f->block_offsets[b];
        const uint64_t below = (UINT64_C(1) << (start % 64)) - 1;
        m->event_first[b] = start < n ? chunk_first[start / 64] + (uint32_t)__builtin_popcountll(chunk_events[start / 64] & below) : count;
    }
    m->event_first[f->block_count] = count;
    m->event_count = count;
    *stack_addr_count = slots;
    *loads = load_count;
    *accesses = access_count;
}

// The operand position (0 a, 1 b) an address is read through from instruction i, or BUSTER_IR_NONE for none: a pointer's
// or 64-bit integer's copy, bitcast, ptrtoint, or inttoptr of an i64; an IR_ADDRESS's base; an i64 addition's operand
// other than its SCCP constant one, and a subtraction's of a constant. A use's position past 2 (a call's argument, a
// phi's incoming value) is never one.
static uint32_t ir_memory_followed(const IrOptimizeWork* work, uint32_t i)
{
    const IrFunction* f = work->function;
    const uint32_t op = f->op[i];
    const uint32_t type = f->type[i];
    const bool wide = type == IR_PTR || type == IR_I64;
    uint32_t position = BUSTER_IR_NONE;
    if ((op == IR_COPY || op == IR_BITCAST || op == IR_PTRTOINT) && wide)
    {
        position = 0;
    }
    else if (op == IR_INTTOPTR && wide && f->type[f->a[i]] == IR_I64)
    {
        position = 0;
    }
    else if (op == IR_ADDRESS)
    {
        position = 0;
    }
    else if ((op == IR_ADD || op == IR_SUB) && type == IR_I64)
    {
        const bool b_constant = work->states[f->b[i]] == IROPT_CONSTANT && f->type[f->b[i]] == IR_I64;
        const bool a_constant = work->states[f->a[i]] == IROPT_CONSTANT && f->type[f->a[i]] == IR_I64;
        position = b_constant ? 0u : op == IR_ADD && a_constant ? 1u : BUSTER_IR_NONE;
    }
    return position;
}

// The slots' first IR_STACK_ADDRs and which are private: from each reachable IR_STACK_ADDR, along the uses of the values
// read through it (ir_memory_followed), while each use keeps the address: a plain load's or store's address operand, or
// the operand a further address is read through, which is then followed too. Any other reachable use (a call's argument,
// a stored value, a phi, a comparison, an observable access) makes the slot escape. `stack` holds the walk's values. The
// values derived from slots are few: the walk reads their uses, not every instruction.
static __attribute__((noinline)) void ir_memory_slots(IrMemoryWork* m, const uint32_t* stack_addrs, uint32_t count, uint32_t* stack)
{
    const IrOptimizeWork* work = m->ir;
    const IrFunction* f = work->function;
    const IrUses* uses = &work->uses;
    for (uint32_t k = 0; k < count; k += 1)
    {
        const uint32_t slot = f->a[stack_addrs[k]];
        m->slot_first[slot] = m->slot_first[slot] == BUSTER_IR_NONE ? stack_addrs[k] : m->slot_first[slot];
    }
    for (uint32_t k = 0; k < count; k += 1)
    {
        const uint32_t slot = f->a[stack_addrs[k]];
        uint32_t depth = 0;
        stack[depth] = stack_addrs[k];
        depth += m->slot_private[slot] != 0 ? 1u : 0u;
        while (depth != 0)
        {
            depth -= 1;
            const uint32_t v = stack[depth];
            for (uint32_t use = uses->offsets[v]; m->slot_private[slot] != 0 && use < uses->offsets[(uint64_t)v + 1]; use += 1)
            {
                const uint32_t user = uses->uses[use].instruction;
                const uint32_t position = uses->uses[use].operand;
                if (work->dominators.rpo_index[work->cfg.instruction_blocks[user]] != BUSTER_DOMINATOR_NONE)
                {
                    const uint32_t kind = ir_memory_kinds[f->op[user]];
                    const bool access = (kind == BUSTER_IR_MEMORY_LOAD || kind == BUSTER_IR_MEMORY_STORE) && (f->flags[user] & BUSTER_IR_OBSERVABLE) == 0;
                    if (position == ir_memory_followed(work, user))
                    {
                        stack[depth] = user;
                        depth += 1;
                    }
                    else if (!(access && position == 0))
                    {
                        m->slot_private[slot] = 0;
                    }
                }
            }
            depth = m->slot_private[slot] != 0 ? depth : 0;
        }
    }
}

// An address's root, index, scale and offset (IrMemoryAddress) from `value`, by steps toward its root from its current
// value: through a conversion (ir_memory_followed's), an IR_ADDRESS (its displacement and its constant index's product
// into the offset, or its index as the address's first), or an addition or subtraction of a constant. The value where
// no step goes on is the root: no such step, a second index, or an offset past int64_t's range. Each step reads the
// current value's operation, type and first operand at once, and that operand's forward, which every step but an
// addition's of a constant left operand moves to, so a step's dependent loads are the operand and its forward (#2826:
// one that chose its operand by the operation first waited on five); the operation then says whether it moves, and
// what it adds to the offset or the index.
static IrMemoryAddress ir_memory_address(const IrOptimizeWork* work, uint32_t value)
{
    const IrFunction* f = work->function;
    const uint32_t n = f->instruction_count;
    const uint8_t* const ops = f->op;
    const uint8_t* const types = f->type;
    const uint32_t* const as = f->a;
    const uint32_t* const bs = f->b;
    const uint32_t* const forward = work->forward;
    const uint8_t* const states = work->states;
    const IrConstant* const values = work->values;
    IrMemoryAddress state = { .root = ir_optimize_forwarded(work, value), .index = BUSTER_IR_NONE };
    bool moved = true;
    while (moved)
    {
        const uint32_t v = state.root;
        const uint32_t op = ops[v];
        const uint32_t type = types[v];
        const uint32_t a = as[v];
        // The first operand's forward, read before the operation decides (an operand past the values is no value).
        const uint32_t through = forward != 0 && a < n ? forward[a] : BUSTER_IR_NONE;
        uint32_t next = through != BUSTER_IR_NONE ? through : a;
        const bool wide = type == IR_PTR || type == IR_I64;
        int64_t sum = state.offset;
        moved = false;
        if (op == IR_INTTOPTR)
        {
            moved = wide && types[a] == IR_I64;
        }
        else if (op == IR_PTRTOINT || op == IR_COPY || op == IR_BITCAST)
        {
            moved = wide;
        }
        else if (op == IR_ADDRESS)
        {
            const IrAddress address = f->addresses[f->c[v]];
            const uint32_t b = bs[v];
            int64_t product = 0;
            if (b == BUSTER_IR_NONE)
            {
                moved = !__builtin_add_overflow(state.offset, address.offset, &sum);
            }
            else if (states[b] == IROPT_CONSTANT && types[b] == IR_I64)
            {
                moved = !__builtin_mul_overflow((int64_t)values[b].low, (int64_t)address.scale, &product) && !__builtin_add_overflow(state.offset, address.offset, &sum) &&
                        !__builtin_add_overflow(sum, product, &sum);
            }
            else if (state.index == BUSTER_IR_NONE)
            {
                moved = !__builtin_add_overflow(state.offset, address.offset, &sum);
                state.index = moved ? ir_optimize_forwarded(work, b) : state.index;
                state.scale = moved ? address.scale : state.scale;
            }
        }
        else if ((op == IR_ADD || op == IR_SUB) && type == IR_I64)
        {
            const uint32_t b = bs[v];
            const bool b_constant = states[b] == IROPT_CONSTANT && types[b] == IR_I64;
            const bool a_constant = states[a] == IROPT_CONSTANT && types[a] == IR_I64;
            const bool left = !b_constant && op == IR_ADD && a_constant;
            const int64_t constant = (int64_t)values[b_constant ? b : a].low;
            if (b_constant || left)
            {
                moved = op == IR_ADD ? !__builtin_add_overflow(state.offset, constant, &sum) : !__builtin_sub_overflow(state.offset, constant, &sum);
                next = left ? ir_optimize_forwarded(work, b) : next;
            }
        }
        if (moved)
        {
            state.offset = sum;
            state.root = next;
        }
    }
    return state;
}

static uint64_t ir_memory_mix(uint64_t hash, uint64_t value)
{
    return (hash ^ value) * BUSTER_IR_MEMORY_HASH_MULTIPLIER;
}

static uint64_t ir_memory_family_hash(uint32_t root, uint32_t index, uint32_t scale)
{
    const uint64_t hash = ir_memory_mix(ir_memory_mix(ir_memory_mix(BUSTER_IR_MEMORY_HASH_BASIS, root), index), index == BUSTER_IR_NONE ? 0 : scale);
    return hash ^ (hash >> 32);
}

static uint64_t ir_memory_key_hash(uint32_t family, int64_t offset, uint32_t type)
{
    const uint64_t hash = ir_memory_mix(ir_memory_mix(ir_memory_mix(BUSTER_IR_MEMORY_HASH_BASIS, family), (uint64_t)offset), type);
    return hash ^ (hash >> 32);
}


// Where key k's bytes end, at most INT64_MAX.
static int64_t ir_memory_key_end(const IrMemoryWork* m, uint32_t k)
{
    int64_t end = 0;
    return __builtin_add_overflow(m->key_offsets[k], (int64_t)ir_memory_bytes(m->key_types[k]), &end) ? INT64_MAX : end;
}

// Whether key a orders before key b of the same family: by offset, then end.
static bool ir_memory_key_before(const IrMemoryWork* m, uint32_t a, uint32_t b)
{
    const int64_t end_a = ir_memory_key_end(m, a);
    const int64_t end_b = ir_memory_key_end(m, b);
    return m->key_offsets[a] != m->key_offsets[b] ? m->key_offsets[a] < m->key_offsets[b] : end_a < end_b;
}

// One family's keys `keys` (of `count`) by offset and end: an insertion sort of a few, a bottom-up merge sort through
// `spare` of more. The sorted keys end in `keys`.
static void ir_memory_sort_family(const IrMemoryWork* m, uint32_t* keys, uint32_t* spare, uint32_t count)
{
    if (count <= 16)
    {
        for (uint32_t k = 1; k < count; k += 1)
        {
            const uint32_t key = keys[k];
            uint32_t at = k;
            while (at != 0 && ir_memory_key_before(m, key, keys[at - 1]))
            {
                keys[at] = keys[at - 1];
                at -= 1;
            }
            keys[at] = key;
        }
    }
    else
    {
        uint32_t* from = keys;
        uint32_t* to = spare;
        for (uint32_t width = 1; width < count; width *= 2)
        {
            for (uint32_t left = 0; left < count; left += 2 * width)
            {
                const uint32_t middle = count - left < width ? count : left + width;
                const uint32_t end = count - left < 2 * width ? count : left + 2 * width;
                uint32_t x = left;
                uint32_t y = middle;
                for (uint32_t out = left; out < end; out += 1)
                {
                    const bool take_y = y < end && (x >= middle || ir_memory_key_before(m, from[y], from[x]));
                    to[out] = take_y ? from[y++] : from[x++];
                }
            }
            uint32_t* swap = from;
            from = to;
            to = swap;
        }
        if (from != keys)
        {
            memcpy(keys, from, (uint64_t)count * sizeof(uint32_t));
        }
    }
}

// The keys another key of their family meets: none where every family has one key; else the keys by family (a counting
// sort, in key order), each family's by offset and end, then a sweep of each with the furthest end so far and its key.
// A key that starts before that end meets that key, and so does every earlier key whose end is past its start, which
// then meets that key too and is marked already.
static __attribute__((noinline)) bool ir_memory_overlaps(IrMemoryWork* m, Arena* scratch)
{
    bool ok = true;
    const uint32_t count = m->key_count;
    if (count != m->family_count)
    {
        uint32_t* starts = ir_allocate(scratch, (uint64_t)m->family_count + 1, sizeof(uint32_t), &ok);
        uint32_t* order = ir_memory_push(scratch, count, sizeof(uint32_t), &ok);
        uint32_t* spare = ir_memory_push(scratch, count, sizeof(uint32_t), &ok);
        for (uint32_t key = 0; ok && key < count; key += 1)
        {
            starts[m->key_families[key] + 1] += 1;
        }
        for (uint32_t family = 0; ok && family < m->family_count; family += 1)
        {
            starts[family + 1] += starts[family];
        }
        for (uint32_t key = 0; ok && key < count; key += 1)
        {
            order[starts[m->key_families[key]]] = key;
            starts[m->key_families[key]] += 1;
        }
        uint32_t first = 0;
        for (uint32_t family = 0; ok && family < m->family_count; family += 1)
        {
            const uint32_t end = starts[family];
            ir_memory_sort_family(m, order + first, spare + first, end - first);
            uint32_t furthest = BUSTER_IR_NONE;
            int64_t reach = INT64_MIN;
            for (uint32_t k = first; k < end; k += 1)
            {
                const uint32_t key = order[k];
                const int64_t key_end = ir_memory_key_end(m, key);
                if (furthest != BUSTER_IR_NONE && m->key_offsets[key] < reach)
                {
                    m->key_overlapped[key] = 1;
                    m->key_overlapped[furthest] = 1;
                }
                furthest = furthest == BUSTER_IR_NONE || key_end > reach ? key : furthest;
                reach = key_end > reach ? key_end : reach;
            }
            first = end;
        }
    }
    return ok;
}

// Each event's record and flags, and each block's writes. A write's class is general memory's, or a lifetime marker's slot's
// where it is private. An access's address goes by its chain of steps to its root (ir_memory_address); a slot's first
// IR_STACK_ADDR stands for each of its addresses and a symbol's first address (in access order) for each of its, so a
// global stored and read again through two symbol_addrs (the lowering makes one at each use) is one family. Its family
// and key are numbered in access order by open-addressed tables of `mask` + 1 buckets (`heads` for families, `key_heads`
// for keys, `symbols`), comparing whole keys. A new key whose bytes meet one of its family's earlier ones marks both
// overlapped, while the family has at most BUSTER_IR_MEMORY_FAMILY_SCAN keys; past that, `crowded` asks for
// ir_memory_overlaps' sort. A volatile slot's access is a write. Returns the accesses; `narrowed` says whether a byte or
// word load may take a wider store's extension (BUSTER_IR_MEMORY_EVENT_NARROW).
static __attribute__((noinline)) uint32_t ir_memory_keys(IrMemoryWork* m, uint32_t* heads, uint32_t* key_heads, uint32_t* symbols, uint64_t mask, bool* narrowed, bool* crowded)
{
    IrOptimizeWork* work = m->ir;
    const IrFunction* f = work->function;
    uint32_t families = 0;
    uint32_t keys = 0;
    uint32_t accesses = 0;
    for (uint32_t b = 0; b < f->block_count; b += 1)
    {
        const uint32_t first = m->event_first[b];
        const uint32_t end = m->event_first[(uint64_t)b + 1];
        const bool executable = work->blocks[b] != 0;
        uint8_t dirty = 0;
        int64_t previous_offset = 0;
        for (uint32_t e = first; e < end; e += 1)
        {
            const uint32_t i = m->events[e];
            const uint32_t kind = m->kinds[e];
            uint32_t class = 0;
            uint32_t value = i;
            uint8_t event = BUSTER_IR_MEMORY_EVENT_WRITE;
            uint32_t key = BUSTER_IR_NONE;
            uint32_t family = BUSTER_IR_NONE;
            int64_t offset = 0;
            if (kind == BUSTER_IR_MEMORY_LIFETIME)
            {
                class = m->slot_private[f->a[i]] != 0 ? 1 + f->a[i] : 0;
            }
            else if (kind != BUSTER_IR_MEMORY_WRITE)
            {
                const IrMemoryAddress state = ir_memory_address(work, f->a[i]);
                uint32_t root = state.root;
                const uint32_t slot = f->op[root] == IR_STACK_ADDR ? f->a[root] : BUSTER_IR_NONE;
                if (slot == BUSTER_IR_NONE || m->slot_volatile[slot] == 0)
                {
                    root = slot != BUSTER_IR_NONE ? m->slot_first[slot] : root;
                    class = slot != BUSTER_IR_NONE && m->slot_private[slot] != 0 ? 1 + slot : 0;
                    if (f->op[root] == IR_SYMBOL_ADDR)
                    {
                        uint64_t bucket = ir_memory_mix(BUSTER_IR_MEMORY_HASH_BASIS, f->a[root]) & mask;
                        while (symbols[bucket] != BUSTER_IR_NONE && f->a[symbols[bucket]] != f->a[root])
                        {
                            bucket = (bucket + 1) & mask;
                        }
                        symbols[bucket] = symbols[bucket] == BUSTER_IR_NONE ? root : symbols[bucket];
                        root = symbols[bucket];
                    }
                    const uint32_t index = state.index;
                    const uint32_t scale = index == BUSTER_IR_NONE ? 0 : state.scale;
                    uint64_t bucket = ir_memory_family_hash(root, index, scale) & mask;
                    while (heads[bucket] != BUSTER_IR_NONE &&
                           !(m->family_roots[heads[bucket]] == root && m->family_indices[heads[bucket]] == index && m->family_scales[heads[bucket]] == scale))
                    {
                        bucket = (bucket + 1) & mask;
                    }
                    if (heads[bucket] == BUSTER_IR_NONE)
                    {
                        heads[bucket] = families;
                        m->family_roots[families] = root;
                        m->family_indices[families] = index;
                        m->family_scales[families] = scale;
                        m->family_keys[families] = 0;
                        m->family_last[families] = BUSTER_IR_NONE;
                        families += 1;
                    }
                    family = heads[bucket];
                    const bool load = kind == BUSTER_IR_MEMORY_LOAD;
                    const uint32_t type = load ? f->type[i] : f->type[f->b[i]];
                    offset = state.offset;
                    bucket = ir_memory_key_hash(family, offset, type) & mask;
                    while (key_heads[bucket] != BUSTER_IR_NONE &&
                           !(m->key_families[key_heads[bucket]] == family && m->key_offsets[key_heads[bucket]] == offset && m->key_types[key_heads[bucket]] == type))
                    {
                        bucket = (bucket + 1) & mask;
                    }
                    if (key_heads[bucket] == BUSTER_IR_NONE)
                    {
                        key_heads[bucket] = keys;
                        m->key_families[keys] = family;
                        m->key_offsets[keys] = offset;
                        m->key_types[keys] = type;
                        m->key_overlapped[keys] = 0;
                        const uint32_t count = m->family_keys[family];
                        const int64_t end_of_key = ir_memory_key_end(m, keys);
                        for (uint32_t other = count < BUSTER_IR_MEMORY_FAMILY_SCAN ? m->family_last[family] : BUSTER_IR_NONE; other != BUSTER_IR_NONE; other = m->key_previous[other])
                        {
                            const bool meet = m->key_offsets[other] < end_of_key && offset < ir_memory_key_end(m, other);
                            m->key_overlapped[other] |= meet ? 1u : 0u;
                            m->key_overlapped[keys] |= meet ? 1u : 0u;
                        }
                        *crowded = *crowded || count >= BUSTER_IR_MEMORY_FAMILY_SCAN;
                        m->key_previous[keys] = m->family_last[family];
                        m->family_last[family] = keys;
                        m->family_keys[family] = count + 1;
                        keys += 1;
                    }
                    key = key_heads[bucket];
                    accesses += 1;
                    if (load)
                    {
                        // A byte or word load just after a plain store of the same bytes' start may take the operand of the
                        // extension it stored (ir_memory_narrow), which the walk decides with the forwards it has then.
                        const bool narrow = executable && e != first && (type == IR_I8 || type == IR_I16) &&
                                            (m->flags[e - 1] & ~BUSTER_IR_MEMORY_EVENT_UNDEF) == BUSTER_IR_MEMORY_EVENT_STORE && m->records[e - 1].family == family &&
                                            previous_offset == offset;
                        event = (uint8_t)(BUSTER_IR_MEMORY_EVENT_LOAD | (narrow ? BUSTER_IR_MEMORY_EVENT_NARROW : 0u));
                        *narrowed = *narrowed || narrow;
                    }
                    else
                    {
                        value = f->b[i];
                        event = (uint8_t)(BUSTER_IR_MEMORY_EVENT_STORE | (f->op[ir_optimize_forwarded(work, value)] == IR_UNDEF ? BUSTER_IR_MEMORY_EVENT_UNDEF : 0u));
                    }
                }
            }
            // A store and a write write their class's memory: a private slot's sets bit 1, any other bit 0.
            dirty |= (uint8_t)((event & BUSTER_IR_MEMORY_EVENT_LOAD) == 0 ? (class != 0 ? 2u : 1u) : 0u);
            m->records[e] = (IrMemoryRecord){ .key = key, .family = family, .class = class, .value = value };
            m->flags[e] = event;
            previous_offset = offset;
        }
        m->dirty[b] = dirty;
    }
    m->family_count = families;
    m->key_count = keys;
    // The writes' spare key and family, past the last: their entry and count nothing reads.
    for (uint32_t e = 0; e < m->event_count; e += 1)
    {
        m->records[e].key = m->records[e].key == BUSTER_IR_NONE ? keys : m->records[e].key;
        m->records[e].family = m->records[e].family == BUSTER_IR_NONE ? families : m->records[e].family;
    }
    return accesses;
}

// Each reachable block's clear entries (bit 0 general memory, bit 1 the private slots'): no path from the end of its
// immediate dominator D to its start, without D again, writes that memory. Every such path ends at a predecessor P of the
// block, which D dominates, and passes through P and through each block between P and D on the dominator tree, entering
// each by a clear path: the greatest fixed point of these equations, from all clear, over the blocks with another
// predecessor than D (`joins`, in reverse postorder) until it holds; a block whose only predecessor is D is clear.
// A path's last barrier (a dirty block or a non-clear entry) replaces the walk from every predecessor up to D. The
// barrier's RPO rank must not exceed D's: D's own writes are already in the inherited state. Each sweep updates these
// summaries after the block's clear bits, with its idom already visited. The first reads a back edge's predecessor as
// clear, the fixed point's start, and solves an acyclic function alone; a later sweep's back edge reads the previous
// sweep's summary, which can only delay losing a clear bit. Once no bit changes, all summaries and equations agree.
static __attribute__((noinline)) bool ir_memory_clear(IrMemoryWork* m, Arena* scratch)
{
    const IrOptimizeWork* work = m->ir;
    const Dominators* d = &work->dominators;
    const uint32_t reachable = d->reachable_count;
    const uint32_t blocks = work->function->block_count;
    const uint32_t* const rpo = d->rpo;
    const uint32_t* const ranks = d->rpo_index;
    const uint32_t* const idoms = d->idom;
    const uint32_t* const offsets = work->cfg.predecessor_offsets;
    const uint32_t* const predecessors = work->cfg.predecessors;
    const uint8_t* const dirty = m->dirty;
    uint8_t* const clear = m->clear;
    bool ok = true;
    uint32_t* joins = ir_memory_push(scratch, reachable, sizeof(uint32_t), &ok);
    IrMemoryBarrier* barriers = ir_memory_push(scratch, blocks, sizeof(IrMemoryBarrier), &ok);
    uint32_t join_count = 0;
    if (ok && reachable != 0)
    {
        memset(clear, 3, blocks);
        barriers[rpo[0]] = (IrMemoryBarrier){ 0 };
    }
    // The first sweep, in reverse postorder: a join's equation reads its predecessors before it, a back edge's (one of
    // the same or a later rank) as clear, the greatest fixed point's start. Without a back edge that is the solution.
    bool cyclic = false;
    for (uint32_t r = 1; ok && r < reachable; r += 1)
    {
        const uint32_t block = rpo[r];
        const uint32_t idom = idoms[block];
        const uint32_t limit = ranks[idom];
        const uint32_t end = offsets[(uint64_t)block + 1];
        bool join = false;
        uint8_t value = 3;
        for (uint32_t edge = offsets[block]; edge < end; edge += 1)
        {
            const uint32_t predecessor = predecessors[edge];
            const uint32_t rank = ranks[predecessor];
            const bool other = rank != BUSTER_DOMINATOR_NONE && predecessor != idom;
            const bool back = other && rank >= r;
            join = join || other;
            cyclic = cyclic || back;
            const IrMemoryBarrier barrier = other && !back ? barriers[predecessor] : (IrMemoryBarrier){ 0 };
            value &= (uint8_t)((barrier.general <= limit ? 1u : 0u) | (barrier.slots <= limit ? 2u : 0u));
        }
        joins[join_count] = r;
        join_count += join;
        clear[block] = value;
        const uint8_t blocked = (uint8_t)(dirty[block] | (uint8_t)~value);
        const IrMemoryBarrier parent = barriers[idom];
        barriers[block] = (IrMemoryBarrier){
            .general = (blocked & 1u) != 0 ? r : parent.general,
            .slots = (blocked & 2u) != 0 ? r : parent.slots,
        };
    }
    // With a back edge, sweeps that read every predecessor's last barrier until no clear bit changes.
    bool changed = ok && cyclic && join_count != 0;
    while (changed)
    {
        changed = false;
        uint32_t k = 0;
        for (uint32_t r = 1; r < reachable; r += 1)
        {
            const uint32_t block = rpo[r];
            const uint32_t idom = idoms[block];
            if (k < join_count && joins[k] == r)
            {
                const uint32_t limit = ranks[idom];
                const uint32_t end = offsets[(uint64_t)block + 1];
                uint8_t value = 3;
                for (uint32_t edge = offsets[block]; value != 0 && edge < end; edge += 1)
                {
                    const uint32_t predecessor = predecessors[edge];
                    if (ranks[predecessor] != BUSTER_DOMINATOR_NONE && predecessor != idom)
                    {
                        const IrMemoryBarrier barrier = barriers[predecessor];
                        value &= (uint8_t)((barrier.general <= limit ? 1u : 0u) | (barrier.slots <= limit ? 2u : 0u));
                    }
                }
                changed = changed || value != clear[block];
                clear[block] = value;
                k += 1;
            }
            const uint8_t blocked = (uint8_t)(dirty[block] | (uint8_t)~clear[block]);
            const IrMemoryBarrier parent = barriers[idom];
            barriers[block] = (IrMemoryBarrier){
                .general = (blocked & 1u) != 0 ? r : parent.general,
                .slots = (blocked & 2u) != 0 ? r : parent.slots,
            };
        }
    }
    return ok;
}

// The rule of a wider store's extension, for a byte or word load ir_memory_keys flagged (BUSTER_IR_MEMORY_EVENT_NARROW):
// where the store just before it stored a zero extension (through the forwards so far), the load takes the extension's
// operand if that has the load's type and isn't an undef. On x86-64 a wider integer's low bytes start at its address, and
// the flag's match of family and offset excludes another byte or a possibly aliasing address. Returns the load itself
// otherwise.
static uint32_t ir_memory_narrow(const IrOptimizeWork* work, uint32_t load, uint32_t store)
{
    const IrFunction* f = work->function;
    uint32_t value = load;
    const uint32_t stored = ir_optimize_forwarded(work, f->b[store]);
    if (f->op[stored] == IR_ZEXT)
    {
        const uint32_t narrow = ir_optimize_forwarded(work, f->a[stored]);
        value = f->type[narrow] == f->type[load] && f->op[narrow] != IR_UNDEF ? narrow : value;
    }
    return value;
}

// The decision: the dominator tree in preorder, each block's events in order, by their records. A write adds to its
// class's count, a store to its class's and its family's and enters its key's last access; a load takes its key's last
// access's value where its epoch is the current one of its class's kind and no write of its class came since but its own
// family's stores, which don't meet its bytes unless another key of its family does (then none came since); otherwise it
// enters itself, or the narrow value of a wider store's extension. Entering a block that isn't clear for a kind takes a new
// epoch of that kind. Leaving a subtree undoes its entries and counts. A load of a block SCCP found unreachable takes
// nothing. Each event's update is made with selects: a write's goes to the spare key and family, and a load that takes a
// value updates the spare key; each event writes its undo record, which counts where its subtree restores and it changed
// an entry or a count. A store's one undo record restores its entry and subtracts its two count increments; epochs belong to
// the frame. The root and its final-child chain need no undo: after their subtrees no sibling or ancestor needs the old
// state. Earlier children, and all descendants of a restoring frame, still restore it. Returns the loads forwarded.
static __attribute__((noinline)) uint32_t ir_memory_walk(IrMemoryWork* m, IrMemoryEntry* entries, uint32_t* class_counts, uint32_t* family_counts, IrMemoryUndo* undo, IrMemoryFrame* frames)
{
    IrOptimizeWork* work = m->ir;
    const IrFunction* f = work->function;
    const Dominators* d = &work->dominators;
    // These columns and their sizes are fixed during the walk. Only the entries, counts and optimizer forwards change.
    const uint32_t* const tree_offsets = d->tree_offsets;
    const uint32_t* const tree_children = d->tree_children;
    const uint32_t* const event_first = m->event_first;
    const uint32_t* const events = m->events;
    const IrMemoryRecord* const records = m->records;
    const uint8_t* const event_flags = m->flags;
    const uint32_t* const key_families = m->key_families;
    const uint8_t* const key_overlapped = m->key_overlapped;
    uint32_t* const forward = work->forward;
    const uint32_t spare = m->key_count;
    uint32_t epochs[2] = { 0, 0 };
    uint32_t next_epoch = 1;
    uint32_t undo_count = 0;
    uint32_t forwarded = 0;
    uint32_t depth = f->block_count != 0 ? 1u : 0u;
    frames[0] = (IrMemoryFrame){ .block = 0 };
    while (depth != 0)
    {
        IrMemoryFrame* frame = &frames[depth - 1];
        if (!frame->entered)
        {
            const uint32_t block = frame->block;
            const bool restore = frame->restore;
            frame->entered = true;
            frame->mark = undo_count;
            frame->child = tree_offsets[block];
            frame->epochs[0] = epochs[0];
            frame->epochs[1] = epochs[1];
            for (uint32_t kind = 0; kind < 2; kind += 1)
            {
                if (((m->clear[block] >> kind) & 1u) == 0)
                {
                    epochs[kind] = next_epoch;
                    next_epoch += 1;
                }
            }
            const bool executable = work->blocks[block] != 0;
            const uint32_t end = event_first[(uint64_t)block + 1];
            for (uint32_t event = event_first[block]; event < end; event += 1)
            {
                const IrMemoryRecord r = records[event];
                const uint32_t flags = event_flags[event];
                const bool load = (flags & BUSTER_IR_MEMORY_EVENT_LOAD) != 0;
                const bool store = (flags & BUSTER_IR_MEMORY_EVENT_STORE) != 0;
                const bool counted = (flags & (BUSTER_IR_MEMORY_EVENT_STORE | BUSTER_IR_MEMORY_EVENT_WRITE)) != 0;
                class_counts[r.class] += counted ? 1u : 0u;
                family_counts[r.family] += store ? 1u : 0u;
                const IrMemoryEntry entry = entries[r.key];
                const uint32_t epoch = epochs[r.class != 0];
                const uint32_t writes = class_counts[r.class] - entry.class_count;
                const bool clean = key_overlapped[r.key] != 0 ? writes == 0 : writes == family_counts[r.family] - entry.family_count;
                const bool taken = load & executable & (entry.epoch == epoch) & clean;
                // What an access that takes nothing enters: a store's stored value through the forwards made so far, a load
                // itself (no forward names it before its turn), or the narrow value of a wider store's extension.
                const uint32_t through = forward[r.value];
                uint32_t value = taken ? entry.value : through != BUSTER_IR_NONE ? through : r.value;
                if (!taken && (flags & BUSTER_IR_MEMORY_EVENT_NARROW) != 0)
                {
                    value = ir_memory_narrow(work, events[event], events[event - 1]);
                }
                undo[undo_count] = (IrMemoryUndo){
                    .key = counted && !store ? BUSTER_IR_NONE : r.key,
                    .class = counted ? r.class : BUSTER_IR_NONE,
                    .entry = entry,
                };
                undo_count += restore && !taken ? 1u : 0u;
                entries[taken ? spare : r.key] = (IrMemoryEntry){
                    .value = value,
                    .class_count = class_counts[r.class],
                    .family_count = family_counts[r.family],
                    .epoch = (flags & BUSTER_IR_MEMORY_EVENT_UNDEF) != 0 ? UINT32_MAX : epoch,
                };
                const uint32_t i = events[event];
                if (load && value != i)
                {
                    forward[i] = value;
                    forwarded += 1;
                }
            }
        }
        const uint32_t child_end = tree_offsets[(uint64_t)frame->block + 1];
        if (frame->child < child_end)
        {
            frames[depth] = (IrMemoryFrame){
                .block = tree_children[frame->child],
                .restore = frame->restore || frame->child + 1 < child_end,
            };
            frame->child += 1;
            depth += 1;
        }
        else
        {
            while (undo_count > frame->mark)
            {
                undo_count -= 1;
                const IrMemoryUndo* record = &undo[undo_count];
                const uint32_t key = record->key;
                const uint32_t class = record->class;
                if (key != BUSTER_IR_NONE)
                {
                    entries[key] = record->entry;
                    if (class != BUSTER_IR_NONE)
                    {
                        family_counts[key_families[key]] -= 1;
                    }
                }
                if (class != BUSTER_IR_NONE)
                {
                    class_counts[class] -= 1;
                }
            }
            epochs[0] = frame->epochs[0];
            epochs[1] = frame->epochs[1];
            depth -= 1;
        }
    }
    return forwarded;
}

// Value numbering with memory on the optimizer's work, after SCCP and the identities: the loads it forwards go to
// work->forward (made here where the identities made none), their number to `forwarded`. Its other columns are scratch's
// and go before it returns. A function with no load or a single access stops after the scan, one whose every key is one
// access's and whose byte and word loads may take no extension after its keys: neither forwards anything. Returns false
// where scratch has no room for them.
static bool ir_optimize_memory(IrOptimizeWork* work, Arena* scratch, uint32_t* forwarded)
{
    const IrFunction* f = work->function;
    const uint32_t n = f->instruction_count;
    bool ok = true;
    // The identities' forwards (#2554), which may name a load this pass forwards: then the forwards are resolved again.
    const bool identities = work->forward != 0;
    if (work->forward == 0 && n != 0)
    {
        work->forward = ir_memory_push(scratch, n, sizeof(uint32_t), &ok);
        if (ok)
        {
            memset(work->forward, 0xff, (uint64_t)n * sizeof(uint32_t));
        }
    }
    const uint64_t mark = scratch->length;
    IrMemoryWork m = { .ir = work };
    // The compressed lists are stored 64 bytes at a time past their counts: room for a whole vector past the last.
    m.events = ir_memory_push(scratch, (uint64_t)n + 16, sizeof(uint32_t), &ok);
    m.kinds = ir_memory_push(scratch, (uint64_t)n + 64, sizeof(uint8_t), &ok);
    m.event_first = ir_memory_push(scratch, (uint64_t)f->block_count + 1, sizeof(uint32_t), &ok);
    uint32_t* stack_addrs = ir_memory_push(scratch, (uint64_t)n + 16, sizeof(uint32_t), &ok);
    const uint64_t chunks = ((uint64_t)n + 63) / 64;
    uint64_t* chunk_events = ir_memory_push(scratch, chunks, sizeof(uint64_t), &ok);
    uint32_t* chunk_first = ir_memory_push(scratch, chunks, sizeof(uint32_t), &ok);
    // The unreachable blocks' operations, a bit each, where a block is unreachable.
    uint64_t* excluded = work->dominators.reachable_count < f->block_count ? ir_allocate(scratch, chunks, sizeof(uint64_t), &ok) : 0;
    for (uint32_t b = 0; ok && excluded != 0 && b < f->block_count; b += 1)
    {
        for (uint32_t i = f->block_offsets[b]; work->dominators.rpo_index[b] == BUSTER_DOMINATOR_NONE && i < f->block_offsets[(uint64_t)b + 1]; i += 1)
        {
            excluded[i / 64] |= UINT64_C(1) << (i % 64);
        }
    }
    uint32_t stack_addr_count = 0;
    // The loads and the accesses among the events: without a load and a second access nothing forwards.
    uint32_t loads = 0;
    uint32_t accesses = 0;
    if (ok)
    {
        ir_memory_scan(&m, excluded, chunk_events, chunk_first, stack_addrs, &stack_addr_count, &loads, &accesses);
    }
    bool live = ok && loads != 0 && accesses >= 2;
    const uint32_t e = m.event_count;
    m.slot_first = ir_memory_push(scratch, f->slot_count, sizeof(uint32_t), &ok);
    m.slot_private = ir_memory_push(scratch, f->slot_count, sizeof(uint32_t), &ok);
    m.slot_volatile = ir_memory_push(scratch, f->slot_count, sizeof(uint32_t), &ok);
    for (uint32_t s = 0; ok && live && s < f->slot_count; s += 1)
    {
        m.slot_first[s] = BUSTER_IR_NONE;
        m.slot_private[s] = (f->slots[s].flags & (BUSTER_IR_SLOT_VOLATILE | BUSTER_IR_SLOT_REGISTER_SAVE_AREA | BUSTER_IR_SLOT_OVERFLOW_AREA)) == 0;
        m.slot_volatile[s] = (f->slots[s].flags & BUSTER_IR_SLOT_VOLATILE) != 0;
    }
    if (ok && live && stack_addr_count != 0)
    {
        uint32_t* stack = ir_memory_push(scratch, (uint64_t)n + 1, sizeof(uint32_t), &ok);
        if (ok)
        {
            ir_memory_slots(&m, stack_addrs, stack_addr_count, stack);
        }
    }
    uint64_t buckets = 16;
    while (buckets < (uint64_t)accesses * 2)
    {
        buckets *= 2;
    }
    m.records = ir_memory_push(scratch, e, sizeof(IrMemoryRecord), &ok);
    m.flags = ir_memory_push(scratch, e, sizeof(uint8_t), &ok);
    uint32_t* heads = ir_memory_push(scratch, buckets, sizeof(uint32_t), &ok);
    uint32_t* key_heads = ir_memory_push(scratch, buckets, sizeof(uint32_t), &ok);
    uint32_t* symbols = ir_memory_push(scratch, buckets, sizeof(uint32_t), &ok);
    m.family_roots = ir_memory_push(scratch, (uint64_t)accesses + 1, sizeof(uint32_t), &ok);
    m.family_indices = ir_memory_push(scratch, (uint64_t)accesses + 1, sizeof(uint32_t), &ok);
    m.family_scales = ir_memory_push(scratch, (uint64_t)accesses + 1, sizeof(uint32_t), &ok);
    m.family_keys = ir_memory_push(scratch, (uint64_t)accesses + 1, sizeof(uint32_t), &ok);
    m.family_last = ir_memory_push(scratch, (uint64_t)accesses + 1, sizeof(uint32_t), &ok);
    m.key_families = ir_memory_push(scratch, (uint64_t)accesses + 1, sizeof(uint32_t), &ok);
    m.key_offsets = ir_memory_push(scratch, (uint64_t)accesses + 1, sizeof(int64_t), &ok);
    m.key_types = ir_memory_push(scratch, (uint64_t)accesses + 1, sizeof(uint32_t), &ok);
    m.key_overlapped = ir_memory_push(scratch, (uint64_t)accesses + 1, sizeof(uint8_t), &ok);
    m.key_previous = ir_memory_push(scratch, (uint64_t)accesses + 1, sizeof(uint32_t), &ok);
    m.dirty = ir_memory_push(scratch, f->block_count, sizeof(uint8_t), &ok);
    m.clear = ir_memory_push(scratch, f->block_count, sizeof(uint8_t), &ok);
    if (ok && live)
    {
        bool narrowed = false;
        bool crowded = false;
        memset(heads, 0xff, buckets * sizeof(uint32_t));
        memset(key_heads, 0xff, buckets * sizeof(uint32_t));
        memset(symbols, 0xff, buckets * sizeof(uint32_t));
        accesses = ir_memory_keys(&m, heads, key_heads, symbols, buckets - 1, &narrowed, &crowded);
        // Where every key is one access's and no byte or word load may take an extension, no load has a source.
        live = m.key_count < accesses || narrowed;
        m.key_overlapped[m.key_count] = 0;
        ok = !live || !crowded || ir_memory_overlaps(&m, scratch);
    }
    IrMemoryEntry* entries = ir_memory_push(scratch, (uint64_t)m.key_count + 1, sizeof(IrMemoryEntry), &ok);
    uint32_t* class_counts = ir_allocate(scratch, (uint64_t)f->slot_count + 1, sizeof(uint32_t), &ok);
    uint32_t* family_counts = ir_allocate(scratch, (uint64_t)m.family_count + 1, sizeof(uint32_t), &ok);
    // Each event writes an undo record, kept or not: one past the events' count.
    IrMemoryUndo* undo = ir_memory_push(scratch, (uint64_t)e + 1, sizeof(IrMemoryUndo), &ok);
    IrMemoryFrame* frames = ir_memory_push(scratch, f->block_count, sizeof(IrMemoryFrame), &ok);
    if (ok && live)
    {
        for (uint32_t key = 0; key <= m.key_count; key += 1)
        {
            entries[key] = (IrMemoryEntry){ .epoch = UINT32_MAX };
        }
        ok = ir_memory_clear(&m, scratch);
    }
    if (ok && live)
    {
        *forwarded += ir_memory_walk(&m, entries, class_counts, family_counts, undo, frames);
        // An identity's operand may be a load forwarded since: each forward names a value that isn't forwarded.
        for (uint32_t i = 0; identities && i < n; i += 1)
        {
            uint32_t root = work->forward[i];
            while (root != BUSTER_IR_NONE && work->forward[root] != BUSTER_IR_NONE)
            {
                root = work->forward[root];
            }
            work->forward[i] = root;
        }
    }
    arena_pop_to(scratch, mark);
    return ok;
}
