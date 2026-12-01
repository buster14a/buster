// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Original conservative loop-invariant motion (#139). Include after ir_optimize.c. Only total, side-effect-free,
// undef-independent operations move into existing dedicated preheaders of reducible natural loops. Each loop's movable
// values are found by one walk of its own blocks, a value at a time (ir_licm_loop_walk, #2979): LICM's one
// implementation (#2924). On the 9700X, under --tier1-passes=+all on sqlite3.c, Lua and musl, the whole-function vector
// sweeps it replaced took 1.07 to 3.00 times its ticks and their worklist twin 1.35 to 1.85, in every size bin
// (buster-performance's scalar-paths-removal-2924-2026-11-17/c-licm-2979). A function where nothing moves is returned as
// it was given, under every policy: *result's function is the input's, and nothing is written to the output. One where
// values move is written once (ir_licm_place, #2831), borrowing the input's tables. Either way the input's arena stays
// alive while the result is read, as with ir_thread's and ir_if_convert's results.

typedef struct IrLicmOptions IrLicmOptions;
struct IrLicmOptions
{
    // Move only the values of vector or mask type (#2781, Tier 1's default policy), each with the movable values its
    // operands are: the constants vector code builds at every use, without the general registers' longer live ranges
    // (#2719). A function without loops isn't classified, a loop that holds no such value is passed over, and each
    // other loop is walked over its own blocks (ir_licm_loop_vectors). A loop that holds a call moves nothing (#2743):
    // every vector and mask register is the caller's across a call, so a value moved out of such a loop is stored and
    // reloaded around each of its calls; a vectorized loop inlined into sqlite3VdbeExec had its two splats moved out of
    // the interpreter's loop, and the function grew from 87 KB to 131 KB, 1,788 call stores more.
    bool vectors;
    // Move what pays for the register it holds through the loop (#2719, Tier 1's policy for functions without vector or
    // mask values; ir_licm_loop_pressure). Every value moved stays live from the preheader through the whole loop, which
    // Tier 1's allocation then spills where its registers run out:
    // - a loop that holds a call moves nothing: across a call a value needs one of the five callee-saved registers, and
    //   the values the loop already keeps across its calls hold them (Lua's interpreter loop: +305% instructions);
    // - a free value (BUSTER_IR_LICM_FREE: a constant, a symbol's or a frame object's address, a cast of no bits, or
    //   arithmetic of free values of the loop alone) moves only as the operand of a costly value that moves: at its
    //   users, selection folds it into an immediate or an address, or it costs nothing;
    // - a truth value stays: a branch tests its comparison's flags, where a hoisted one takes a register and a setcc;
    // - a loop moves at most BUSTER_IR_LICM_REGISTERS costly general-register values, less the ones live through it.
    // `vectors` takes precedence over it.
    bool pressure;
    // The function is verified already (IrOptimizeWork.validated, #2719: Tier 1's): its preparation builds the CFG and
    // the loops without verifying it again, and with `pressure` and no undef, no use lists. Either way the pass checks
    // the operands of the values it moves (ir_licm_place); the rest of its result is the input's, as valid as it was.
    bool validated;
    // With `validated`, the function's CFG (ssa_ir_promote_graph's), which the preparation borrows (#1379), or
    // null.
    const IrCfg* graph;
};

// IrLicmOptions.pressure's register budget: the general registers Tier 1 allocates past rsp, rbp and its scratch ones,
// less two for the loop's own temporaries.
#define BUSTER_IR_LICM_REGISTERS 12
// ir_licm_classify's `free` kinds: 1, a value at no cost where it is used (a constant, an address, a cast of no bits); 2,
// arithmetic that is free where its operands are free values of the loop (a constant's sum or an address's offset).
#define BUSTER_IR_LICM_FREE 1
#define BUSTER_IR_LICM_FREE_ARITHMETIC 2
// IrLicmWork.candidate's states under IrLicmOptions.pressure: a costly movable value moves; a free one is pending until
// a moving value reads it (ir_licm_loop_pressure's closure), then kept.
#define BUSTER_IR_LICM_MOVES 1
#define BUSTER_IR_LICM_KEPT 2
#define BUSTER_IR_LICM_PENDING 3

typedef struct IrLicmResult IrLicmResult;
struct IrLicmResult
{
    IrFunction function;
    uint32_t moved;
    uint32_t eligible_loops;
    uint32_t skipped_loops;
    // IrLicmOptions.pressure and .vectors: the eligible loops passed over because they hold a call.
    uint32_t called_loops;
    // The moved values merged into an equal one moved to the same preheader (ir_licm_merge).
    uint32_t merged;
    // The instructions the loop walks visited.
    uint64_t visits;
    uint64_t scratch_bytes;
};

typedef struct IrLicmWork IrLicmWork;
struct IrLicmWork
{
    IrOptimizeWork ir;
    Dominators loops;
    uint32_t* destination;
    uint32_t* available;
    uint8_t* safe;
    uint8_t* tainted;
    uint8_t* candidate;
    // IrLicmOptions.pressure: each value's BUSTER_IR_LICM_FREE kind (0 costly), and the loop walk's stamps of the values
    // outside a loop it has counted live through it.
    uint8_t* free_kinds;
    uint32_t* counted;
    // The values sent to a preheader so far.
    uint32_t moves;
    IrLicmResult statistics;
};

static __attribute__((unused)) IrLicmOptions ir_licm_options(void)
{
    const IrLicmOptions options = { 0 };
    return options;
}

// IrLicmOptions.pressure's screen (#2719), before any analysis: whether a verified function may have a loop that holds no
// call, the only loop the policy moves values out of. Every cycle has an edge to a block at or before its source (the
// edge that leaves its last block in the function's order), and a loop without a call has a cycle of blocks that hold
// no call (an IR_CALL or IR_CALL_INDIRECT, as ir_licm_analyze's bitset finds them). So a function where no such edge
// joins two blocks without a call moves nothing under the policy, and Tier 1 passes it over without the preparation's
// CFG, loop analysis and use lists; one where some edge does may still hold a call in each loop, which ir_licm_analyze
// then finds. The operations go 64 at a time, a call's block by a cursor over the blocks' offsets that only goes
// forward; the terminators of the blocks without a call are read one at a time, as ir_build_cfg reads them: there is
// one a block, and a gather of them (64 uops on Zen 5) would cost more than the loads. True where the bitset doesn't
// fit in `scratch`, which it leaves as it was.
static __attribute__((unused)) bool ir_licm_pressure_screen(const IrFunction* f, Arena* scratch)
{
    const uint64_t mark = scratch->length;
    const uint64_t words = ((uint64_t)f->block_count + 63) / 64;
    bool ok = true;
    uint64_t* callers = ir_allocate(scratch, words, sizeof(uint64_t), &ok);
    uint32_t block = 0;
    for (uint64_t first = 0; ok && words != 0 && first < f->instruction_count; first += 64)
    {
        const uint64_t count = f->instruction_count - first < 64 ? f->instruction_count - first : 64;
        const __mmask64 valid = count == 64 ? UINT64_MAX : (UINT64_C(1) << count) - 1;
        const __m512i operations = _mm512_maskz_loadu_epi8(valid, f->op + first);
        __mmask64 calls = _mm512_mask_cmpeq_epi8_mask(valid, operations, _mm512_set1_epi8(IR_CALL)) | _mm512_mask_cmpeq_epi8_mask(valid, operations, _mm512_set1_epi8(IR_CALL_INDIRECT));
        while (calls != 0)
        {
            const uint64_t call = first + (uint64_t)__builtin_ctzll(calls);
            while (f->block_offsets[block + 1] <= call)
            {
                block += 1;
            }
            callers[block / 64] |= UINT64_C(1) << (block % 64);
            calls &= calls - 1;
        }
    }
    bool found = !ok;
    for (uint64_t word = 0; !found && word < words; word += 1)
    {
        const uint64_t blocks = f->block_count - word * 64;
        const uint64_t valid = blocks >= 64 ? UINT64_MAX : (UINT64_C(1) << blocks) - 1;
        uint64_t sources = ~callers[word] & valid;
        while (!found && sources != 0)
        {
            const uint32_t source = (uint32_t)(word * 64 + (uint64_t)__builtin_ctzll(sources));
            const uint32_t last = f->block_offsets[source + 1] - 1;
            const uint32_t edges = ir_successor_count(f, last);
            for (uint32_t edge = 0; !found && edge < edges; edge += 1)
            {
                const uint32_t target = ir_successor(f, last, edge);
                found = target <= source && (callers[target / 64] >> (target % 64) & 1) == 0;
            }
            sources &= sources - 1;
        }
    }
    arena_pop_to(scratch, mark);
    return found;
}

// Whether a function has an undef, whose users ir_licm_classify taints through the use lists: the operations 64 at a
// time.
static bool ir_licm_has_undef(const IrFunction* f)
{
    bool found = false;
    for (uint64_t first = 0; !found && first < f->instruction_count; first += 64)
    {
        const uint64_t count = f->instruction_count - first < 64 ? f->instruction_count - first : 64;
        const __mmask64 valid = count == 64 ? UINT64_MAX : (UINT64_C(1) << count) - 1;
        const __m512i operations = _mm512_maskz_loadu_epi8(valid, f->op + first);
        found = _mm512_mask_cmpeq_epi8_mask(valid, operations, _mm512_set1_epi8(IR_UNDEF)) != 0;
    }
    return found;
}

// IrLicmOptions.pressure's free kinds by operation (BUSTER_IR_LICM_FREE and _ARITHMETIC): a truncation and the pointer
// and bit casts change no bits a register holds.
static const uint8_t ir_licm_free[BUSTER_IR_OP_TABLE] = {
    [IR_CONST] = BUSTER_IR_LICM_FREE,
    [IR_SYMBOL_ADDR] = BUSTER_IR_LICM_FREE,
    [IR_STACK_ADDR] = BUSTER_IR_LICM_FREE,
    [IR_INTTOPTR] = BUSTER_IR_LICM_FREE,
    [IR_PTRTOINT] = BUSTER_IR_LICM_FREE,
    [IR_BITCAST] = BUSTER_IR_LICM_FREE,
    [IR_COPY] = BUSTER_IR_LICM_FREE,
    [IR_TRUNC] = BUSTER_IR_LICM_FREE,
    [IR_ADD] = BUSTER_IR_LICM_FREE_ARITHMETIC,
    [IR_SUB] = BUSTER_IR_LICM_FREE_ARITHMETIC,
    [IR_MUL] = BUSTER_IR_LICM_FREE_ARITHMETIC,
    [IR_NEG] = BUSTER_IR_LICM_FREE_ARITHMETIC,
    [IR_ADDRESS] = BUSTER_IR_LICM_FREE_ARITHMETIC,
};

static void ir_licm_classify(IrLicmWork* work)
{
    const IrFunction* f = work->ir.function;
    static const uint8_t safe[BUSTER_IR_OP_TABLE] = {
        [IR_VCONST] = 1,
        [IR_VCMP] = 2,
        [IR_VSELECT] = 1,
        [IR_SHL] = 3,
        [IR_LSHR] = 3,
        [IR_ASHR] = 3,
        [IR_INTRINSIC] = 4,
        [IR_CONST] = 1, [IR_PARAM] = 1, [IR_COPY] = 1,
        [IR_ADD] = 1, [IR_SUB] = 1, [IR_MUL] = 1,
        [IR_AND] = 1, [IR_OR] = 1, [IR_XOR] = 1, [IR_NEG] = 1, [IR_NOT] = 1,
        [IR_FNEG] = 1, [IR_ICMP] = 1, [IR_SELECT] = 1,
        [IR_TRUNC] = 1, [IR_ZEXT] = 1, [IR_SEXT] = 1,
        [IR_INTTOPTR] = 1, [IR_PTRTOINT] = 1, [IR_BITCAST] = 1,
        [IR_STACK_ADDR] = 1, [IR_SYMBOL_ADDR] = 1, [IR_ADDRESS] = 1,
    };
    for (uint32_t i = 0; i < f->instruction_count; i += 1)
    {
        work->destination[i] = work->ir.cfg.instruction_blocks[i];
        if (f->op[i] == IR_UNDEF)
        {
            work->tainted[i] = 1;
            ir_optimize_enqueue(&work->ir, i);
        }
    }
    while (work->ir.queued_count != 0)
    {
        const uint32_t value = ir_optimize_dequeue(&work->ir);
        for (uint32_t use = work->ir.uses.offsets[value]; use < work->ir.uses.offsets[(uint64_t)value + 1]; use += 1)
        {
            const uint32_t user = work->ir.uses.uses[use].instruction;
            if (work->tainted[user] == 0)
            {
                work->tainted[user] = 1;
                ir_optimize_enqueue(&work->ir, user);
            }
        }
    }
    for (uint64_t first = 0; first < f->instruction_count; first += 16)
    {
        const uint32_t count = f->instruction_count - first < 16 ? f->instruction_count - first : 16;
        const __mmask16 valid = (UINT32_C(1) << count) - 1;
        const __m128i operations = _mm_maskz_loadu_epi8(valid, f->op + first);
        const __m128i kinds = _mm512_castsi512_si128(_mm512_permutex2var_epi8(_mm512_loadu_si512(safe), _mm512_zextsi128_si512(operations), _mm512_loadu_si512(safe + 64)));
        const __m128i tainted = _mm_maskz_loadu_epi8(valid, work->tainted + first);
        const __m128i flags = _mm_maskz_loadu_epi8(valid, f->flags + first);
        const __m128i types = _mm_maskz_loadu_epi8(valid, f->type + first);
        const __mmask16 integer_compare = _mm_cmpeq_epi8_mask(kinds, _mm_set1_epi8(2)) & _mm_cmplt_epu8_mask(flags, _mm_set1_epi8(IR_SIMD_LANE_F32));
        // Packed variable shifts are total even for oversized counts. Scalar shifts keep their fault exclusion.
        const __mmask16 vector_shift = _mm_cmpeq_epi8_mask(kinds, _mm_set1_epi8(3)) & _mm_cmpge_epu8_mask(types, _mm_set1_epi8(IR_V4I32)) & _mm_cmple_epu8_mask(types, _mm_set1_epi8(IR_V16I32));
        const __m512i discriminators = _mm512_maskz_loadu_epi32(valid, f->c + first);
        // A splat, the width changes, the permutes, the conversions, the scalar shifts, the lane operations and the
        // ternary kinds (#1840: extract to permute2, consecutive kinds, a ternary one's `c` its kind in the low byte and
        // its third operand's place past it), the AES rounds, the reductions, the lanes' unary operations, the floating
        // operations at their own rounding (which read no MXCSR and set none of its flags), the bit shuffles into a mask
        // and the quadword operations are pure and total.
        const __m512i kind_bits = _mm512_and_si512(discriminators, _mm512_set1_epi32(BUSTER_IR_INTRINSIC_KIND));
        const __mmask16 ternary = _mm512_cmpge_epu32_mask(kind_bits, _mm512_set1_epi32(BUSTER_IR_INTRINSIC_TERNARY)) &
                                  _mm512_cmplt_epu32_mask(kind_bits, _mm512_set1_epi32(BUSTER_IR_INTRINSIC_TERNARY_END));
        const __mmask16 splat = _mm_cmpeq_epi8_mask(kinds, _mm_set1_epi8(4)) & (_mm512_cmpeq_epi32_mask(discriminators, _mm512_set1_epi32(BUSTER_IR_INTRINSIC_SPLAT)) |
                                                                          (_mm512_cmpge_epu32_mask(discriminators, _mm512_set1_epi32(BUSTER_IR_INTRINSIC_EXTRACT)) &
                                                                           _mm512_cmple_epu32_mask(discriminators, _mm512_set1_epi32(BUSTER_IR_INTRINSIC_LANE_OP))) | ternary |
                                                                           _mm512_cmpeq_epi32_mask(discriminators, _mm512_set1_epi32(BUSTER_IR_INTRINSIC_AES)) |
                                                                           _mm512_cmpeq_epi32_mask(discriminators, _mm512_set1_epi32(BUSTER_IR_INTRINSIC_REDUCE)) |
                                                                           _mm512_cmpeq_epi32_mask(discriminators, _mm512_set1_epi32(BUSTER_IR_INTRINSIC_LANE_UNARY)) |
                                                                           _mm512_cmpeq_epi32_mask(discriminators, _mm512_set1_epi32(BUSTER_IR_INTRINSIC_FROUND)) |
                                                                           _mm512_cmpeq_epi32_mask(discriminators, _mm512_set1_epi32(BUSTER_IR_INTRINSIC_BITSHUFFLE)) |
                                                                           _mm512_cmpeq_epi32_mask(discriminators, _mm512_set1_epi32(BUSTER_IR_INTRINSIC_QUADWORD_OP)) |
                                                                           _mm512_cmpeq_epi32_mask(discriminators, _mm512_set1_epi32(BUSTER_IR_INTRINSIC_PAIRWISE)));
        const __mmask16 eligible = (_mm_cmpeq_epi8_mask(kinds, _mm_set1_epi8(1)) | integer_compare | vector_shift | splat) & _mm_cmpeq_epi8_mask(tainted, _mm_setzero_si128());
        _mm_mask_storeu_epi8(work->safe + first, valid, _mm_maskz_set1_epi8(eligible, 1));
        if (work->free_kinds != NULL)
        {
            const __m128i free_kinds = _mm512_castsi512_si128(_mm512_permutex2var_epi8(_mm512_loadu_si512(ir_licm_free), _mm512_zextsi128_si512(operations), _mm512_loadu_si512(ir_licm_free + 64)));
            _mm_mask_storeu_epi8(work->free_kinds + first, valid, free_kinds);
        }
    }
}

static uint32_t ir_licm_preheader(const IrLicmWork* work, uint32_t loop)
{
    const IrCfg* cfg = &work->ir.cfg;
    const uint32_t header = work->loops.loop_header[loop];
    uint32_t preheader = BUSTER_IR_NONE;
    uint32_t entries = 0;
    for (uint32_t edge = cfg->predecessor_offsets[header]; edge < cfg->predecessor_offsets[(uint64_t)header + 1]; edge += 1)
    {
        const uint32_t predecessor = cfg->predecessors[edge];
        if (work->loops.rpo_index[predecessor] != BUSTER_DOMINATOR_NONE && !dominators_loop_contains(&work->loops, loop, predecessor))
        {
            entries += 1;
            preheader = predecessor;
        }
    }
    if (work->loops.loop_irreducible[loop] != 0 || entries != 1 || cfg->successor_offsets[(uint64_t)preheader + 1] - cfg->successor_offsets[preheader] != 1)
    {
        preheader = BUSTER_IR_NONE;
    }
    return preheader;
}

// The walk of one loop (#2781, #2979), over the loop's own blocks in place of the whole function: the motion of a
// function of many loops then costs each loop's size, not the function's for each. In reverse postorder a value comes
// after its operands (a phi's aside, and a phi doesn't move), so one pass forward finds the movable values: the safe ones
// of the loop whose operands are each a movable value of the loop or a value whose block dominates the preheader.
// `candidate` is the walk's state (1 movable), current for the values `available` stamps with this walk's `epoch`: a
// value the walk hasn't stamped doesn't move, whatever another loop's walk left there. Returns the reverse-postorder
// index past the loop's last block, and in *found the movable values of vector or mask type. With `budget`
// (IrLicmOptions.pressure), a truth value doesn't move, a free value is BUSTER_IR_LICM_PENDING, and a costly
// general-register value moves while *budget lasts, each taking one: in reverse postorder, so the header's come first.
static uint32_t ir_licm_loop_walk(IrLicmWork* work, uint32_t loop, uint32_t preheader, uint32_t epoch, uint32_t* found, uint32_t* budget)
{
    const IrFunction* f = work->ir.function;
    const Dominators* loops = &work->loops;
    const uint32_t* rpo = work->ir.dominators.rpo;
    // The header is the first of the loop's blocks in reverse postorder; the walk ends at the last one.
    const uint32_t first = work->ir.dominators.rpo_index[loops->loop_header[loop]];
    uint32_t end = first;
    *found = 0;
    for (uint32_t r = first, left = loops->loop_size[loop]; left != 0 && r < work->ir.dominators.reachable_count; r += 1)
    {
        const uint32_t block = rpo[r];
        const bool member = dominators_loop_contains(loops, loop, block);
        left -= member;
        end = member ? r + 1 : end;
        for (uint32_t i = f->block_offsets[block]; member && i < f->block_offsets[(uint64_t)block + 1]; i += 1)
        {
            bool movable = work->safe[i] != 0 && dominators_loop_contains(loops, loop, work->destination[i]);
            const uint32_t mask = movable ? ir_value_mask3(f, i) : 0;
            const uint32_t operands[3] = { f->a[i], f->b[i], (mask & 4) != 0 ? ir_value_third(f, i) : BUSTER_IR_NONE };
            // Whether every operand is a free value of the loop (IrLicmOptions.pressure's free arithmetic).
            bool free_operands = mask != 0;
            for (uint32_t k = 0; k < 3; k += 1)
            {
                if (((mask >> k) & 1) != 0)
                {
                    const uint32_t operand = operands[k];
                    const bool inside = dominators_loop_contains(loops, loop, work->destination[operand]);
                    movable = movable && (inside ? work->available[operand] == epoch && work->candidate[operand] != 0 : dominators_dominates(loops, work->destination[operand], preheader));
                    free_operands = free_operands && inside && work->candidate[operand] == BUSTER_IR_LICM_PENDING;
                }
            }
            uint8_t state = movable;
            if (budget != NULL)
            {
                const bool costless = work->free_kinds[i] == BUSTER_IR_LICM_FREE || (work->free_kinds[i] == BUSTER_IR_LICM_FREE_ARITHMETIC && free_operands);
                const bool general = (f->type[i] >= IR_I8 && f->type[i] <= IR_I64) || f->type[i] == IR_PTR;
                const bool charged = movable && !costless && general;
                movable = movable && f->type[i] != IR_I1 && (!charged || *budget != 0);
                *budget -= charged && movable;
                state = !movable ? 0 : costless ? BUSTER_IR_LICM_PENDING : BUSTER_IR_LICM_MOVES;
            }
            work->available[i] = epoch;
            work->candidate[i] = state;
            *found += movable && f->type[i] >= IR_V4I32;
        }
        work->statistics.visits += member ? f->block_offsets[(uint64_t)block + 1] - f->block_offsets[block] : 0;
    }
    return end;
}

// IrLicmOptions.vectors' motion of one loop (#2781): the walk (ir_licm_loop_walk), then one pass backward that keeps the
// movable values of vector or mask type and, before it reaches them, the movable values their operands are, and sends
// each kept value to the preheader (`candidate` 2 for kept).
static void ir_licm_loop_vectors(IrLicmWork* work, uint32_t loop, uint32_t preheader, uint32_t epoch, uint64_t* holders)
{
    const IrFunction* f = work->ir.function;
    const Dominators* loops = &work->loops;
    const uint32_t* rpo = work->ir.dominators.rpo;
    const uint32_t first = work->ir.dominators.rpo_index[loops->loop_header[loop]];
    uint32_t found = 0;
    const uint32_t end = ir_licm_loop_walk(work, loop, preheader, epoch, &found, NULL);
    for (uint32_t r = end; found != 0 && r != first; r -= 1)
    {
        const uint32_t block = rpo[r - 1];
        const bool member = dominators_loop_contains(loops, loop, block);
        for (uint32_t i = f->block_offsets[(uint64_t)block + 1]; member && i != f->block_offsets[block]; i -= 1)
        {
            const uint32_t value = i - 1;
            const bool vector = f->type[value] >= IR_V4I32;
            if (work->candidate[value] == 2 || (work->candidate[value] == 1 && vector))
            {
                const uint32_t mask = ir_value_mask3(f, value);
                const uint32_t operands[3] = { f->a[value], f->b[value], (mask & 4) != 0 ? ir_value_third(f, value) : BUSTER_IR_NONE };
                for (uint32_t k = 0; k < 3; k += 1)
                {
                    if (((mask >> k) & 1) != 0 && work->available[operands[k]] == epoch && work->candidate[operands[k]] == 1)
                    {
                        work->candidate[operands[k]] = 2;
                    }
                }
                work->destination[value] = preheader;
                work->moves += 1;
                if (vector)
                {
                    holders[preheader / 64] |= UINT64_C(1) << (preheader % 64);
                }
            }
        }
    }
}

// The unrestricted motion of one loop (#2979): the walk (ir_licm_loop_walk) sends every movable value to the preheader.
static void ir_licm_loop_all(IrLicmWork* work, uint32_t loop, uint32_t preheader, uint32_t epoch)
{
    const IrFunction* f = work->ir.function;
    const Dominators* loops = &work->loops;
    const uint32_t* rpo = work->ir.dominators.rpo;
    const uint32_t first = work->ir.dominators.rpo_index[loops->loop_header[loop]];
    uint32_t found = 0;
    const uint32_t end = ir_licm_loop_walk(work, loop, preheader, epoch, &found, NULL);
    for (uint32_t r = first; r < end; r += 1)
    {
        const uint32_t block = rpo[r];
        const bool member = dominators_loop_contains(loops, loop, block);
        for (uint32_t i = f->block_offsets[block]; member && i < f->block_offsets[(uint64_t)block + 1]; i += 1)
        {
            if (work->available[i] == epoch && work->candidate[i] != 0)
            {
                work->destination[i] = preheader;
                work->moves += 1;
            }
        }
    }
}

// IrLicmOptions.pressure's motion of one loop that holds no call (#2719). First the general-register values live through
// it, each counted once: its header's phis and the costly values from outside that its instructions read (a phi's
// incoming values aside, which live only to the header; the extra values of the few operations with more than three
// operands aren't counted). What is left of BUSTER_IR_LICM_REGISTERS is the walk's budget (ir_licm_loop_walk). Then one
// pass backward keeps each free value that a moving or kept value reads, before it reaches it (a value comes after its
// operands), and every moving or kept value goes to the preheader; the other free values stay at their users.
static void ir_licm_loop_pressure(IrLicmWork* work, uint32_t loop, uint32_t preheader, uint32_t epoch)
{
    const IrFunction* f = work->ir.function;
    const Dominators* loops = &work->loops;
    const uint32_t* rpo = work->ir.dominators.rpo;
    const uint32_t header = loops->loop_header[loop];
    const uint32_t first = work->ir.dominators.rpo_index[header];
    uint32_t through = 0;
    for (uint32_t r = first, left = loops->loop_size[loop]; left != 0 && r < work->ir.dominators.reachable_count; r += 1)
    {
        const uint32_t block = rpo[r];
        const bool member = dominators_loop_contains(loops, loop, block);
        left -= member;
        for (uint32_t i = f->block_offsets[block]; member && i < f->block_offsets[(uint64_t)block + 1]; i += 1)
        {
            const bool phi = f->op[i] == IR_PHI;
            through += phi && block == header && ((f->type[i] >= IR_I8 && f->type[i] <= IR_I64) || f->type[i] == IR_PTR);
            const uint32_t mask = phi ? 0 : ir_value_mask3(f, i);
            const uint32_t operands[3] = { f->a[i], f->b[i], (mask & 4) != 0 ? ir_value_third(f, i) : BUSTER_IR_NONE };
            for (uint32_t k = 0; k < 3; k += 1)
            {
                const uint32_t operand = operands[k];
                const bool read = ((mask >> k) & 1) != 0;
                const bool counts = read && work->free_kinds[operand] != BUSTER_IR_LICM_FREE && work->counted[operand] != epoch &&
                                    ((f->type[operand] >= IR_I8 && f->type[operand] <= IR_I64) || f->type[operand] == IR_PTR) &&
                                    !dominators_loop_contains(loops, loop, work->destination[operand]);
                if (counts)
                {
                    work->counted[operand] = epoch;
                }
                through += counts;
            }
        }
    }
    uint32_t budget = through < BUSTER_IR_LICM_REGISTERS ? BUSTER_IR_LICM_REGISTERS - through : 0;
    uint32_t found = 0;
    const uint32_t end = ir_licm_loop_walk(work, loop, preheader, epoch, &found, &budget);
    for (uint32_t r = end; r != first; r -= 1)
    {
        const uint32_t block = rpo[r - 1];
        const bool member = dominators_loop_contains(loops, loop, block);
        for (uint32_t i = f->block_offsets[(uint64_t)block + 1]; member && i != f->block_offsets[block]; i -= 1)
        {
            const uint32_t value = i - 1;
            const uint8_t state = work->available[value] == epoch ? work->candidate[value] : 0;
            if (state == BUSTER_IR_LICM_MOVES || state == BUSTER_IR_LICM_KEPT)
            {
                const uint32_t mask = ir_value_mask3(f, value);
                const uint32_t operands[3] = { f->a[value], f->b[value], (mask & 4) != 0 ? ir_value_third(f, value) : BUSTER_IR_NONE };
                for (uint32_t k = 0; k < 3; k += 1)
                {
                    if (((mask >> k) & 1) != 0 && work->available[operands[k]] == epoch && work->candidate[operands[k]] == BUSTER_IR_LICM_PENDING)
                    {
                        work->candidate[operands[k]] = BUSTER_IR_LICM_KEPT;
                    }
                }
                work->destination[value] = preheader;
                work->moves += 1;
            }
        }
    }
}

static IrError ir_licm_analyze(IrLicmWork* work, Arena* scratch, IrLicmOptions options)
{
    bool ok = true;
    uint32_t* order = ir_allocate(scratch, work->loops.loop_count, sizeof(uint32_t), &ok);
    // IrLicmOptions.vectors: the blocks that hold a safe value of vector or mask type, where it is or where an inner
    // loop's motion put it. A loop whose body has none of them moves nothing, and its instructions are not walked.
    const uint64_t words = ((uint64_t)work->ir.function->block_count + 63) / 64;
    uint64_t* holders = options.vectors ? ir_allocate(scratch, words, sizeof(uint64_t), &ok) : 0;
    for (uint32_t i = 0; ok && options.vectors && i < work->ir.function->instruction_count; i += 1)
    {
        if (work->safe[i] != 0 && work->ir.function->type[i] >= IR_V4I32)
        {
            holders[work->destination[i] / 64] |= UINT64_C(1) << (work->destination[i] % 64);
        }
    }
    // IrLicmOptions.pressure and .vectors: the blocks that hold a call, 64 operations at a time. A loop whose body has
    // one moves nothing, and its instructions are not walked.
    const bool pressure = options.pressure && !options.vectors;
    const bool calls = pressure || options.vectors;
    uint64_t* callers = calls ? ir_allocate(scratch, words, sizeof(uint64_t), &ok) : 0;
    for (uint64_t first = 0; ok && calls && first < work->ir.function->instruction_count; first += 64)
    {
        const uint64_t count = work->ir.function->instruction_count - first < 64 ? work->ir.function->instruction_count - first : 64;
        const __mmask64 valid = count == 64 ? UINT64_MAX : (UINT64_C(1) << count) - 1;
        const __m512i operations = _mm512_maskz_loadu_epi8(valid, work->ir.function->op + first);
        __mmask64 calls = _mm512_mask_cmpeq_epi8_mask(valid, operations, _mm512_set1_epi8(IR_CALL)) | _mm512_mask_cmpeq_epi8_mask(valid, operations, _mm512_set1_epi8(IR_CALL_INDIRECT));
        while (calls != 0)
        {
            const uint32_t block = work->destination[first + (uint64_t)__builtin_ctzll(calls)];
            callers[block / 64] |= UINT64_C(1) << (block % 64);
            calls &= calls - 1;
        }
    }
    for (uint32_t loop = 0; ok && loop < work->loops.loop_count; loop += 1)
    {
        uint32_t at = loop;
        while (at != 0 && work->loops.loop_size[order[at - 1]] > work->loops.loop_size[loop])
        {
            order[at] = order[at - 1];
            at -= 1;
        }
        order[at] = loop;
    }
    for (uint32_t at = 0; ok && at < work->loops.loop_count; at += 1)
    {
        const uint32_t loop = order[at];
        const uint32_t preheader = ir_licm_preheader(work, loop);
        if (preheader == BUSTER_IR_NONE)
        {
            work->statistics.skipped_loops += 1;
        }
        else
        {
            work->statistics.eligible_loops += 1;
            bool held = !options.vectors;
            const uint64_t* body = work->loops.loop_bodies + (uint64_t)loop * work->loops.row_words;
            for (uint64_t word = 0; !held && word < words; word += 1)
            {
                held = (body[word] & holders[word]) != 0;
            }
            bool called = false;
            for (uint64_t word = 0; calls && word < words; word += 1)
            {
                called = called || (body[word] & callers[word]) != 0;
            }
            work->statistics.called_loops += called;
            held = held && !(options.vectors && called);
            if (pressure)
            {
                if (!called)
                {
                    ir_licm_loop_pressure(work, loop, preheader, at + 1);
                }
            }
            else if (held && options.vectors)
            {
                ir_licm_loop_vectors(work, loop, preheader, at + 1, holders);
            }
            else if (held)
            {
                ir_licm_loop_all(work, loop, preheader, at + 1);
            }
        }
    }
    const IrError error = ok ? IR_OK : IR_ERROR_MEMORY;
    return error;
}

// An array of `count` items of `bytes` each, 64-byte aligned and unwritten (ir_allocate zeroes what this pass's copy
// overwrites whole), or null with *ok false where it doesn't fit.
static void* ir_licm_reserve(Arena* arena, uint64_t count, uint64_t bytes, bool* ok)
{
    void* result = 0;
    if (*ok && count != 0)
    {
        result = arena_push_array(arena, count, bytes, 64);
        *ok = result != 0;
    }
    return result;
}

// An exclusive prefix sum of `count` 32-bit values in place, 16 at a time: each vector's inclusive scan in four shifted
// additions, less its own values, plus the sum of the vectors before it.
static void ir_licm_exclusive_scan(uint32_t* values, uint64_t count)
{
    const __m512i zero = _mm512_setzero_si512();
    __m512i carry = zero;
    for (uint64_t first = 0; first < count; first += 16)
    {
        const uint64_t lanes = count - first < 16 ? count - first : 16;
        const __mmask16 valid = (__mmask16)((UINT32_C(1) << lanes) - 1);
        const __m512i own = _mm512_maskz_loadu_epi32(valid, values + first);
        __m512i sum = _mm512_add_epi32(own, _mm512_alignr_epi32(own, zero, 15));
        sum = _mm512_add_epi32(sum, _mm512_alignr_epi32(sum, zero, 14));
        sum = _mm512_add_epi32(sum, _mm512_alignr_epi32(sum, zero, 12));
        sum = _mm512_add_epi32(sum, _mm512_alignr_epi32(sum, zero, 8));
        _mm512_mask_storeu_epi32(values + first, valid, _mm512_add_epi32(_mm512_sub_epi32(sum, own), carry));
        carry = _mm512_add_epi32(carry, _mm512_permutexvar_epi32(_mm512_set1_epi32(15), sum));
    }
}

// values[first..end) = their own indices plus `delta`, 16 at a time.
static void ir_licm_number(uint32_t* values, uint32_t first, uint32_t end, int32_t delta)
{
    const __m512i lanes = _mm512_set_epi32(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
    for (uint32_t at = first; at < end; at += 16)
    {
        const uint32_t count = end - at < 16 ? end - at : 16;
        const __mmask16 valid = (__mmask16)((UINT32_C(1) << count) - 1);
        _mm512_mask_storeu_epi32(values + at, valid, _mm512_add_epi32(lanes, _mm512_set1_epi32((int32_t)at + delta)));
    }
}

// Copies the input's instructions [from, from + count) to the result's [to, to + count), 16 at a time: their byte columns
// as they are, and their a, b and c with each operand that is a value in [lo, hi) renumbered by `values`, the others as
// they are. Each instruction's value mask is its opcode's operand bits, the optional ones where present (ir_value_mask's),
// by two 128-byte tables' lookups, as ir_thread_escapes reads them. A renumbered operand is written lane by lane: an
// operand in the range is a few per 16 where few values move, and a zmm gather costs 64 uops on Zen 5.
static void ir_licm_copy(const IrFunction* f, IrFunction* view, uint32_t from, uint32_t to, uint32_t count, const uint32_t* values, uint32_t lo, uint32_t hi)
{
    if (count != 0)
    {
        memcpy(view->op + to, f->op + from, count);
        memcpy(view->type + to, f->type + from, count);
        memcpy(view->flags + to, f->flags + from, count);
        memcpy(view->alignment_log2 + to, f->alignment_log2 + from, count);
    }
    const uint32_t* const sources[3] = { f->a, f->b, f->c };
    uint32_t* const targets[3] = { view->a, view->b, view->c };
    const __m512i fixed_table_low = _mm512_loadu_si512(ir_operand_table);
    const __m512i fixed_table_high = _mm512_loadu_si512(ir_operand_table + 64);
    const __m512i optional_table_low = _mm512_loadu_si512(ir_optional_table);
    const __m512i optional_table_high = _mm512_loadu_si512(ir_optional_table + 64);
    const __m512i low = _mm512_set1_epi32((int32_t)lo);
    const __m512i width = _mm512_set1_epi32((int32_t)(hi - lo));
    for (uint32_t first = 0; first < count; first += 16)
    {
        const uint32_t lanes = count - first < 16 ? count - first : 16;
        const __mmask16 valid = (__mmask16)((UINT32_C(1) << lanes) - 1);
        const __m128i op = _mm_maskz_loadu_epi8(valid, f->op + from + first);
        const __m512i fixed = _mm512_cvtepu8_epi32(_mm512_castsi512_si128(_mm512_permutex2var_epi8(fixed_table_low, _mm512_zextsi128_si512(op), fixed_table_high)));
        const __m512i optional = _mm512_cvtepu8_epi32(_mm512_castsi512_si128(_mm512_permutex2var_epi8(optional_table_low, _mm512_zextsi128_si512(op), optional_table_high)));
        for (uint32_t k = 0; k < 3; k += 1)
        {
            const __m512i bit = _mm512_set1_epi32((int32_t)(1u << k));
            const __m512i operand = _mm512_maskz_loadu_epi32(valid, sources[k] + from + first);
            _mm512_mask_storeu_epi32(targets[k] + to + first, valid, operand);
            const __mmask16 present = _mm512_cmpneq_epi32_mask(operand, _mm512_set1_epi32(-1));
            const __mmask16 used = valid & (_mm512_test_epi32_mask(fixed, bit) | (_mm512_test_epi32_mask(optional, bit) & present));
            uint32_t renumbered = _mm512_mask_cmplt_epu32_mask(used, _mm512_sub_epi32(operand, low), width);
            while (renumbered != 0)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(renumbered);
                targets[k][to + first + lane] = values[sources[k][from + first + lane]];
                renumbered &= renumbered - 1;
            }
        }
    }
}

// The extra array, in its input layout (each phi's pairs, call's arguments and intrinsic's or scatter's extra values
// where they were, so the calls' records stay the input's), with each of those values in [lo, hi) renumbered. The
// operations that have them are found 64 at a time.
static void ir_licm_copy_extra(const IrFunction* f, IrFunction* view, const uint32_t* values, uint32_t lo, uint32_t hi)
{
    if (f->extra_count != 0)
    {
        memcpy(view->extra, f->extra, (uint64_t)f->extra_count * 4);
    }
    for (uint64_t first = 0; f->extra_count != 0 && first < f->instruction_count; first += 64)
    {
        const uint64_t count = f->instruction_count - first < 64 ? f->instruction_count - first : 64;
        const __mmask64 valid = count == 64 ? UINT64_MAX : (UINT64_C(1) << count) - 1;
        const __m512i operations = _mm512_maskz_loadu_epi8(valid, f->op + first);
        __mmask64 more = _mm512_mask_cmpeq_epi8_mask(valid, operations, _mm512_set1_epi8(IR_PHI)) | _mm512_mask_cmpeq_epi8_mask(valid, operations, _mm512_set1_epi8(IR_CALL)) |
                         _mm512_mask_cmpeq_epi8_mask(valid, operations, _mm512_set1_epi8(IR_CALL_INDIRECT)) | _mm512_mask_cmpeq_epi8_mask(valid, operations, _mm512_set1_epi8(IR_INTRINSIC)) |
                         _mm512_mask_cmpeq_epi8_mask(valid, operations, _mm512_set1_epi8(IR_SCATTER));
        while (more != 0)
        {
            const uint32_t i = (uint32_t)(first + (uint64_t)__builtin_ctzll(more));
            const uint32_t op = f->op[i];
            const bool call = op == IR_CALL || op == IR_CALL_INDIRECT;
            // A phi's values are its pairs' second words; the others' are consecutive.
            const uint32_t words = op == IR_PHI ? f->b[i] : call ? f->calls[f->b[i]].argument_count : ir_extra_value_count(f, i);
            const uint32_t start = op == IR_PHI ? f->a[i] + 1 : call ? f->calls[f->b[i]].argument_first : words != 0 ? ir_intrinsic_extra(f->c[i]) : 0;
            const uint32_t stride = op == IR_PHI ? 2 : 1;
            for (uint32_t k = 0; k < words; k += 1)
            {
                const uint32_t word = start + k * stride;
                const uint32_t value = f->extra[word];
                view->extra[word] = value - lo < hi - lo ? values[value] : value;
            }
            more &= more - 1;
        }
    }
}

// Merges the values moved to one preheader that repeat one before them in its group (#3479): the same operation, type,
// flags and alignment, and the same operands, each read through `values` where it is in [lo, hi) (a moved value's
// place, or the place of the one it repeats), and so the same bits. Each repeat's entry in `values` becomes the earlier
// one's place; returns how many. GVN, which runs before LICM, keeps a value of an inner loop apart from the same value
// of an outer one, whose register would then live through the inner loop. Once both move to the outer loop's preheader
// that reason is gone, and two registers hold one value through the loop: matmul_f32's `i * n`, for a[i * n + k] in its
// middle loop and c[i * n + j] in its inner one. A value with operands past its direct ones (a phi's, a call's, an
// intrinsic's) is never merged. Each value's keys are compared with those of the BUSTER_IR_LICM_MERGE_WINDOW values
// before it, 16 at a time, in `keys` (four columns of `count`): a group of thousands (test-ir-licm's generated loops)
// costs a few vectors a value, not one per earlier value.
#define BUSTER_IR_LICM_MERGE_WINDOW 64
static uint32_t ir_licm_merge(const IrFunction* f, const uint32_t* group, uint32_t count, uint32_t* values, uint32_t lo, uint32_t hi, uint32_t* keys)
{
    uint32_t merged = 0;
    uint32_t* const columns[4] = { keys, keys + count, keys + 2 * (uint64_t)count, keys + 3 * (uint64_t)count };
    for (uint32_t g = 0; g < count; g += 1)
    {
        const uint32_t v = group[g];
        const uint32_t op = f->op[v];
        const uint32_t mask = ir_value_mask(f, v);
        const uint32_t operands[3] = { f->a[v], f->b[v], f->c[v] };
        uint32_t key[4] = { op | (uint32_t)f->type[v] << 8 | (uint32_t)f->flags[v] << 16 | (uint32_t)f->alignment_log2[v] << 24, 0, 0, 0 };
        for (uint32_t k = 0; k < 3; k += 1)
        {
            const uint32_t operand = operands[k];
            key[k + 1] = ((mask >> k) & 1) != 0 && operand - lo < hi - lo ? values[operand] : operand;
        }
        // Never equal to another key: an operation with more operands.
        key[0] = ir_operand_more[op] != 0 ? UINT32_MAX - g : key[0];
        uint32_t match = BUSTER_IR_NONE;
        for (uint32_t first = g > BUSTER_IR_LICM_MERGE_WINDOW ? g - BUSTER_IR_LICM_MERGE_WINDOW : 0; match == BUSTER_IR_NONE && first < g; first += 16)
        {
            const uint32_t lanes = g - first < 16 ? g - first : 16;
            __mmask16 equal = (__mmask16)((UINT32_C(1) << lanes) - 1);
            for (uint32_t k = 0; k < 4; k += 1)
            {
                equal = _mm512_mask_cmpeq_epi32_mask(equal, _mm512_maskz_loadu_epi32(equal, columns[k] + first), _mm512_set1_epi32((int32_t)key[k]));
            }
            match = equal != 0 ? first + (uint32_t)__builtin_ctz(equal) : match;
        }
        for (uint32_t k = 0; k < 4; k += 1)
        {
            columns[k][g] = key[k];
        }
        values[v] = match != BUSTER_IR_NONE ? values[group[match]] : values[v];
        merged += match != BUSTER_IR_NONE;
    }
    return merged;
}

// LICM's result where values moved (#2831), written once into `output`: each moved value at its preheader's end, before
// its terminator, after the values moved there from blocks earlier in reverse postorder (and earlier in their block), so
// that each comes after its operands; every other instruction stays in its block and order. Only the positions between
// the first event (a value moved out of its block, or a preheader's terminator that values go before) and the last one
// change, so an operand outside that range keeps its index and the columns outside it are copied whole. The blocks, their
// edges and the dominator tree are the input's, and so are the tables: the result borrows the constants, the calls, the
// labels and the input's other tables, as ir_thread's and ir_if_convert's results do, and its extra array keeps the
// input's layout with its values renumbered. The moved values are checked against the input's dominator tree, each
// operand defined earlier in the value's new block or in a block that dominates it; every other use keeps its dominance,
// since a preheader dominates its loop. Before #2831 the motion built the reordered function in scratch, its CFG, the
// optimizer's rewrite of it (which also dropped the unreachable blocks) and a full verification, which Tier 1's optimizer
// then repeats on its own result: sqlite3VdbeExec's 45,000 instructions paid 35.8 M instructions for two moved values
// (buster-performance's tier1-vector-width-localization-2831-2026-11-20).
static IrCheck ir_licm_place(IrLicmWork* work, Arena* output, Arena* scratch, IrFunction* result)
{
    const IrFunction* f = work->ir.function;
    const uint32_t n = f->instruction_count;
    const uint32_t blocks = f->block_count;
    const uint32_t* const homes = work->ir.cfg.instruction_blocks;
    const uint32_t* const destination = work->destination;
    const uint64_t mark = output->length;
    bool ok = true;
    // The moved values in the input's order; each block's moved-in count (`incoming`), then its group's start in
    // `groups` (`starts`), and its moved-out count; and each block's offset change (`shift`).
    uint32_t* movers = ir_licm_reserve(scratch, work->moves, 4, &ok);
    uint32_t* groups = ir_licm_reserve(scratch, work->moves, 4, &ok);
    uint32_t* targets = ir_licm_reserve(scratch, work->moves, 4, &ok);
    uint32_t* incoming = ir_allocate(scratch, (uint64_t)blocks + 1, 4, &ok);
    uint32_t* starts = ir_licm_reserve(scratch, (uint64_t)blocks + 1, 4, &ok);
    uint32_t* outgoing = ir_allocate(scratch, blocks, 4, &ok);
    uint32_t* shift = ir_licm_reserve(scratch, (uint64_t)blocks + 1, 4, &ok);
    uint32_t* values = ir_licm_reserve(scratch, n, 4, &ok);
    // Each run of unmoved instructions in the range: its first input index, its first result index and its length.
    uint32_t* runs = ir_licm_reserve(scratch, ((uint64_t)work->moves * 2 + 1) * 3, 4, &ok);
    // Each moved value's place, and its group's keys (ir_licm_merge).
    uint32_t* places = ir_licm_reserve(scratch, work->moves, 4, &ok);
    uint32_t* keys = ir_licm_reserve(scratch, (uint64_t)work->moves * 4, 4, &ok);
    IrFunction view = *f;
    view.op = ir_licm_reserve(output, n, 1, &ok);
    view.type = ir_licm_reserve(output, n, 1, &ok);
    view.flags = ir_licm_reserve(output, n, 1, &ok);
    view.alignment_log2 = ir_licm_reserve(output, n, 1, &ok);
    view.a = ir_licm_reserve(output, n, 4, &ok);
    view.b = ir_licm_reserve(output, n, 4, &ok);
    view.c = ir_licm_reserve(output, n, 4, &ok);
    view.block_offsets = ir_licm_reserve(output, (uint64_t)blocks + 1, 4, &ok);
    view.extra = ir_licm_reserve(output, f->extra_count, 4, &ok);
    IrCheck check = ir_check(ok ? IR_OK : IR_ERROR_MEMORY, BUSTER_IR_NONE, 0);
    // The moved values, 16 instructions at a time: those whose destination isn't their block.
    uint32_t moved = 0;
    for (uint32_t first = 0; check.error == IR_OK && first < n; first += 16)
    {
        const uint32_t count = n - first < 16 ? n - first : 16;
        const __mmask16 valid = (__mmask16)((UINT32_C(1) << count) - 1);
        uint32_t moving = _mm512_mask_cmpneq_epu32_mask(valid, _mm512_maskz_loadu_epi32(valid, destination + first), _mm512_maskz_loadu_epi32(valid, homes + first));
        while (moving != 0)
        {
            const uint32_t value = first + (uint32_t)__builtin_ctz(moving);
            movers[moved] = value;
            moved += 1;
            incoming[destination[value]] += 1;
            outgoing[homes[value]] += 1;
            moving &= moving - 1;
        }
    }
    // The preheaders values move to, in the blocks' order, 16 blocks at a time; each block's offset change, the
    // exclusive prefix sum of the blocks' moved-in less moved-out counts; and each preheader's group start.
    uint32_t preheaders = 0;
    for (uint32_t first = 0; check.error == IR_OK && first < blocks; first += 16)
    {
        const uint32_t count = blocks - first < 16 ? blocks - first : 16;
        const __mmask16 valid = (__mmask16)((UINT32_C(1) << count) - 1);
        const __m512i in = _mm512_maskz_loadu_epi32(valid, incoming + first);
        _mm512_mask_storeu_epi32(shift + first, valid, _mm512_sub_epi32(in, _mm512_maskz_loadu_epi32(valid, outgoing + first)));
        _mm512_mask_storeu_epi32(starts + first, valid, in);
        uint32_t receiving = _mm512_mask_cmpneq_epu32_mask(valid, in, _mm512_setzero_si512());
        while (receiving != 0)
        {
            targets[preheaders] = first + (uint32_t)__builtin_ctz(receiving);
            preheaders += 1;
            receiving &= receiving - 1;
        }
    }
    if (check.error == IR_OK && moved != 0)
    {
        shift[blocks] = 0;
        starts[blocks] = 0;
        ir_licm_exclusive_scan(shift, (uint64_t)blocks + 1);
        ir_licm_exclusive_scan(starts, (uint64_t)blocks + 1);
        // Each preheader's group, in reverse postorder of the blocks the values come from and in their order there
        // (ir_licm_loop_walk's order, operands first): the blocks that values leave, a few, read in that order.
        for (uint32_t r = 0; r < work->ir.dominators.reachable_count; r += 1)
        {
            const uint32_t block = work->ir.dominators.rpo[r];
            for (uint32_t at = f->block_offsets[block]; outgoing[block] != 0 && at < f->block_offsets[(uint64_t)block + 1]; at += 16)
            {
                const uint32_t end = f->block_offsets[(uint64_t)block + 1];
                const uint32_t count = end - at < 16 ? end - at : 16;
                const __mmask16 valid = (__mmask16)((UINT32_C(1) << count) - 1);
                uint32_t moving = _mm512_mask_cmpneq_epu32_mask(valid, _mm512_maskz_loadu_epi32(valid, destination + at), _mm512_set1_epi32((int32_t)block));
                while (moving != 0)
                {
                    const uint32_t value = at + (uint32_t)__builtin_ctz(moving);
                    groups[starts[destination[value]]] = value;
                    starts[destination[value]] += 1;
                    moving &= moving - 1;
                }
            }
        }
        // The range whose positions change, and in it the new index of each instruction: an unmoved one's index plus the
        // values moved in before it less the ones moved out before it, a moved one its place in its group. The events
        // in the input's order: a moved value (one fewer after it) and a preheader's terminator (its group before it).
        const uint32_t lo = movers[0] < f->block_offsets[targets[0] + 1] - 1 ? movers[0] : f->block_offsets[targets[0] + 1] - 1;
        const uint32_t last = f->block_offsets[targets[preheaders - 1] + 1] - 1;
        const uint32_t hi = (movers[moved - 1] > last ? movers[moved - 1] : last) + 1;
        int32_t delta = 0;
        uint32_t run_count = 0;
        uint32_t next_mover = 0;
        uint32_t next_target = 0;
        for (uint32_t at = lo; at < hi;)
        {
            const uint32_t mover = next_mover < moved ? movers[next_mover] : n;
            const uint32_t terminator = next_target < preheaders ? f->block_offsets[targets[next_target] + 1] - 1 : n;
            const uint32_t event = mover < terminator ? mover : terminator;
            const uint32_t end = event < hi ? event : hi;
            ir_licm_number(values, at, end, delta);
            runs[run_count * 3] = at;
            runs[run_count * 3 + 1] = (uint32_t)((int32_t)at + delta);
            runs[run_count * 3 + 2] = end - at;
            run_count += end > at;
            // A moved value is never a terminator, so at most one event ends a run.
            const bool at_terminator = next_target < preheaders && end == terminator;
            const bool at_mover = next_mover < moved && end == mover;
            if (at_terminator)
            {
                const uint32_t target = targets[next_target];
                const uint32_t count = incoming[target];
                const uint32_t place = (uint32_t)((int32_t)terminator + delta);
                for (uint32_t k = 0; k < count; k += 1)
                {
                    values[groups[starts[target] - count + k]] = place + k;
                }
                delta += (int32_t)count;
                next_target += 1;
                at = terminator;
            }
            else
            {
                delta -= at_mover;
                next_mover += at_mover;
                at = end + at_mover;
            }
        }
        // The columns: before the range, each run in it, each moved value and after the range. A moved value that
        // repeats one before it in its preheader is read as that one (ir_licm_merge), and stays where it was moved,
        // without users, for the optimizer's dead-code removal.
        for (uint32_t k = 0; k < moved; k += 1)
        {
            places[k] = values[movers[k]];
        }
        for (uint32_t p = 0; p < preheaders; p += 1)
        {
            const uint32_t count = incoming[targets[p]];
            work->statistics.merged += ir_licm_merge(f, groups + starts[targets[p]] - count, count, values, lo, hi, keys);
        }
        ir_licm_copy(f, &view, 0, 0, lo, values, lo, hi);
        for (uint32_t run = 0; run < run_count; run += 1)
        {
            ir_licm_copy(f, &view, runs[run * 3], runs[run * 3 + 1], runs[run * 3 + 2], values, lo, hi);
        }
        for (uint32_t k = 0; k < moved; k += 1)
        {
            ir_licm_copy(f, &view, movers[k], places[k], 1, values, lo, hi);
        }
        ir_licm_copy(f, &view, hi, hi, n - hi, values, lo, hi);
        ir_licm_copy_extra(f, &view, values, lo, hi);
        for (uint32_t k = 0; k < moved; k += 1)
        {
            values[movers[k]] = places[k];
        }
        for (uint32_t first = 0; first <= blocks; first += 16)
        {
            const uint32_t count = blocks + 1 - first < 16 ? blocks + 1 - first : 16;
            const __mmask16 valid = (__mmask16)((UINT32_C(1) << count) - 1);
            const __m512i offsets = _mm512_maskz_loadu_epi32(valid, f->block_offsets + first);
            _mm512_mask_storeu_epi32(view.block_offsets + first, valid, _mm512_add_epi32(offsets, _mm512_maskz_loadu_epi32(valid, shift + first)));
        }
        // Each moved value's operands, at their new places: defined earlier in its new block, or in a block that
        // dominates it.
        for (uint32_t k = 0; check.error == IR_OK && k < moved; k += 1)
        {
            const uint32_t value = movers[k];
            const uint32_t block = destination[value];
            const uint32_t place = values[value];
            const uint32_t mask = ir_value_mask3(f, value);
            const uint32_t operands[3] = { f->a[value], f->b[value], (mask & 4) != 0 ? ir_value_third(f, value) : BUSTER_IR_NONE };
            for (uint32_t operand = 0; check.error == IR_OK && operand < 3; operand += 1)
            {
                const uint32_t read = operands[operand];
                const bool used = ((mask >> operand) & 1) != 0;
                const uint32_t defined = used && read < n ? destination[read] : BUSTER_IR_NONE;
                const uint32_t position = read - lo < hi - lo ? values[read] : read;
                const bool dominated = used && read < n && (defined == block ? position < place : dominators_dominates(&work->loops, defined, block));
                check = !used || dominated ? check : ir_check(IR_ERROR_DOMINANCE, place, operand);
            }
        }
        // A moved value's debug origin is none: it may run before its original lexical block is entered.
        if (check.error == IR_OK && f->debug != NULL)
        {
            ir_licm_number(values, 0, lo, 0);
            ir_licm_number(values, hi, n, 0);
            check.error = ir_debug_create(output, &view, f->debug) ? IR_OK : IR_ERROR_MEMORY;
        }
        if (check.error == IR_OK && f->debug != NULL)
        {
            ir_debug_remap(f, &view, values, NULL, NULL);
            for (uint32_t k = 0; view.debug != NULL && k < moved; k += 1)
            {
                view.debug->origins[values[movers[k]]] = BUSTER_IR_NONE;
            }
        }
    }
    // A function where nothing moved (the walks' moves all found a value's own block) is the input's.
    if (check.error == IR_OK && moved == 0)
    {
        arena_pop_to(output, mark);
        view = *f;
    }
    else if (check.error == IR_OK)
    {
        view.arena_bytes = output->length - mark;
    }
    if (check.error == IR_OK)
    {
        work->statistics.moved = moved;
        *result = view;
    }
    else
    {
        arena_pop_to(output, mark);
    }
    return check;
}

static __attribute__((unused)) IrCheck ir_optimize_licm(const IrFunction* function, Arena* output, Arena* scratch, IrLicmOptions options, IrLicmResult* result)
{
    const uint64_t om = output->length;
    const uint64_t sm = scratch->length;
    IrLicmWork work = { 0 };
    IrCheck check = ir_check(IR_ERROR_METADATA, BUSTER_IR_NONE, 0);
    // The natural loops come with the preparation's dominator tree, from one analysis (#2719). A function past the loop
    // analysis' limits is refused (IR_ERROR_UNSUPPORTED), and goes on as it was.
    work.ir.dominator_outputs = BUSTER_DOMINATOR_LOOPS;
    work.ir.validated = options.validated;
    work.ir.graph = options.validated ? options.graph : 0;
    // IrLicmOptions.pressure reads the use lists only to taint what an undef reaches (ir_licm_classify): a verified
    // function without one builds none.
    work.ir.without_uses = options.validated && options.pressure && !options.vectors && !ir_licm_has_undef(function);
    if (output != scratch)
    {
        check = ir_optimize_prepare(&work.ir, function, output, scratch, true);
    }
    if (check.error == IR_OK)
    {
        work.loops = work.ir.dominators;
    }
    // A function without loops moves nothing, and isn't classified.
    const bool looped = check.error == IR_OK && work.loops.loop_count != 0;
    if (looped)
    {
        bool ok = true;
        const uint64_t n = function->instruction_count;
        work.destination = ir_allocate(scratch, n, 4, &ok);
        work.available = ir_allocate(scratch, n, 4, &ok);
        work.safe = ir_allocate(scratch, n, 1, &ok);
        work.tainted = ir_allocate(scratch, n, 1, &ok);
        work.candidate = ir_allocate(scratch, n, 1, &ok);
        work.free_kinds = options.pressure && !options.vectors ? ir_allocate(scratch, n, 1, &ok) : NULL;
        work.counted = options.pressure && !options.vectors ? ir_allocate(scratch, n, 4, &ok) : NULL;
        check.error = ok ? IR_OK : IR_ERROR_MEMORY;
    }
    if (looped && check.error == IR_OK)
    {
        ir_licm_classify(&work);
        check.error = ir_licm_analyze(&work, scratch, options);
    }
    // A function where nothing moves stays the caller's, unwritten; one where values move is placed (ir_licm_place).
    const bool rewritten = looped && check.error == IR_OK && work.moves != 0;
    if (rewritten)
    {
        check = ir_licm_place(&work, output, scratch, &work.statistics.function);
    }
    if (check.error == IR_OK)
    {
        work.statistics.function = rewritten ? work.statistics.function : *function;
        work.statistics.scratch_bytes = scratch->length - sm;
        *result = work.statistics;
    }
    else
    {
        arena_pop_to(output, om);
    }
    arena_pop_to(scratch, sm);
    return check;
}
