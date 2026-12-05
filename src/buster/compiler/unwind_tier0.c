// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Derive one bounded native CFI descriptor from Tier 0's fixed frame, without changing its producer. Include after
// unwind.c, tier0.c and x86_semantics.c. unwind_tier0 uses batched resolved effects (#2924: its twin, which resolved
// them one record at a time, went with the 9700X's gate, 1.11 to 2.54 times its ticks at every size). It leaves the
// descriptor untouched on failure and allocates nothing.
//
// This is an opt-in consumer of successful, valid baseline Tier0Code, after successful branch sizing. The caller
// supplies count final byte offsets and the sized function length, and freezes the records through encoding. Encoder
// and semantics tables are initialized. These producer contracts replace generic record validation or measuring the
// instructions again; the checks here establish the supported frame shape and its control-flow edges.
//
// Entry and calls use the ordinary SysV called-function convention. Compiler-private save slots and the return slot
// are not corrupted through escaped pointers or callees. Arbitrary pointer aliases are not proved here. Explicit
// RSP-relative stores must still have a fixed, bounded interval disjoint from those slots. Raw entry points, special
// calling conventions, inline assembly and records transformed after sizing are outside this contract.

#define BUSTER_UNWIND_TIER0_BATCH 8

// The general registers a preserving frame may push past the callee-saved ones (#147, Tier0Code.frame_preserved): the
// caller-saved ones, rax, rcx, rdx, rsi, rdi and r8 to r11.
#define UNWIND_TIER0_PRESERVABLE                                                                                          \
    (1u << X86_REGISTER_RAX | 1u << X86_REGISTER_RCX | 1u << X86_REGISTER_RDX | 1u << X86_REGISTER_RSI | 1u << X86_REGISTER_RDI | \
     1u << X86_REGISTER_R8 | 1u << X86_REGISTER_R9 | 1u << X86_REGISTER_R10 | 1u << X86_REGISTER_R11)

static const uint8_t unwind_tier0_saved_registers[] = {
    X86_REGISTER_RBX,
    X86_REGISTER_RBP,
    X86_REGISTER_R12,
    X86_REGISTER_R13,
    X86_REGISTER_R14,
    X86_REGISTER_R15,
};

// Only the unprefixed direct branches that Tier 0 lists for branch sizing. A condition's adjacent catalogue forms
// also include SETcc and CMOV, so a numerical range over the condition forms would not prove this property.
static bool unwind_tier0_branch(uint32_t form)
{
    bool result = true;
    switch (form)
    {
        case X86_FORM_JMP_REL8:
        case X86_FORM_JMP_REL32:
        case X86_FORM_JO_REL8:
        case X86_FORM_JO_REL32:
        case X86_FORM_JNO_REL8:
        case X86_FORM_JNO_REL32:
        case X86_FORM_JB_REL8:
        case X86_FORM_JB_REL32:
        case X86_FORM_JAE_REL8:
        case X86_FORM_JAE_REL32:
        case X86_FORM_JE_REL8:
        case X86_FORM_JE_REL32:
        case X86_FORM_JNE_REL8:
        case X86_FORM_JNE_REL32:
        case X86_FORM_JBE_REL8:
        case X86_FORM_JBE_REL32:
        case X86_FORM_JA_REL8:
        case X86_FORM_JA_REL32:
        case X86_FORM_JS_REL8:
        case X86_FORM_JS_REL32:
        case X86_FORM_JNS_REL8:
        case X86_FORM_JNS_REL32:
        case X86_FORM_JP_REL8:
        case X86_FORM_JP_REL32:
        case X86_FORM_JNP_REL8:
        case X86_FORM_JNP_REL32:
        case X86_FORM_JL_REL8:
        case X86_FORM_JL_REL32:
        case X86_FORM_JGE_REL8:
        case X86_FORM_JGE_REL32:
        case X86_FORM_JLE_REL8:
        case X86_FORM_JLE_REL32:
        case X86_FORM_JG_REL8:
        case X86_FORM_JG_REL32:
            break;
        default:
            result = false;
            break;
    }
    return result;
}

static bool unwind_tier0_adjustment(const X86Instruction* record, bool subtract, uint32_t* amount)
{
    const bool form = subtract ? record->form == X86_FORM_SUB_RM64_IMM8 || record->form == X86_FORM_SUB_RM64_IMM32 :
                                record->form == X86_FORM_ADD_RM64_IMM8 || record->form == X86_FORM_ADD_RM64_IMM32;
    const uint64_t value = form ? x86_immediate_value(record->form, record->immediate, 0) : 0;
    const bool result = form && record->mode == BUSTER_X86_REGISTER_DIRECT && record->rm == X86_REGISTER_RSP && value > 0 && value <= INT32_MAX;
    if (result)
    {
        *amount = (uint32_t)value;
    }
    return result;
}

// Structural bounds only: final_offsets is branch sizing's already finalized column, not a claim about independently
// supplied machine bytes. The last record has no sentinel offset; its end is the explicit function size.
static bool unwind_tier0_offset(const Tier0Code* code, const uint32_t* final_offsets, uint32_t size, uint32_t record)
{
    const uint32_t end = record + 1 < code->count ? final_offsets[record + 1] : size;
    return final_offsets[record] < end && end <= size;
}

// Whether a function's last record ends it: the epilogue's ret, or for a frameless function (no push, reservation or
// frame pointer: the CFA rsp + 8 throughout) a ud2, which never returns, as the terminal builtins' helper is
// (c_builtin_terminal_helpers.c, __builtin_trap's and __builtin_unreachable's, #523).
static bool unwind_tier0_end(const X86Instruction* record, bool frameless, uint8_t pop_slots)
{
    return pop_slots != 0 ? record->form == X86_FORM_RET_IMM16 && record->immediate == (int32_t)((uint32_t)pop_slots * BUSTER_ABI_SLOT_BYTES) :
                            record->form == X86_FORM_RET || (frameless && record->form == X86_FORM_UD2);
}

static bool unwind_tier0_store(const X86Instruction* record, const X86Effects* effects, uint32_t frame_size, uint32_t pushes)
{
    const bool memory = (record->mode & BUSTER_X86_MODE_MEMORY) != 0;
    const bool writes = (x86_effects_role(effects, BUSTER_X86_ROLE_RM) & BUSTER_X86_ROLE_WRITE) != 0;
    const bool base = (record->mode & BUSTER_X86_MODE_BASE) != 0 && record->rm == X86_REGISTER_RSP;
    const bool index = (record->mode & BUSTER_X86_MODE_INDEX) != 0 && record->index == X86_REGISTER_RSP;
    bool result = true;
    if (memory && writes && (base || index))
    {
        // A symbolic displacement, segment base or indexed bit-string can move the store outside its nominal span.
        const uint32_t bytes = x86_form_description(record->form)->operand_bytes;
        const bool fixed = record->mode == BUSTER_X86_MEMORY_BASE && record->form == x86_semantics_row(record->form) &&
                           (effects->memory & BUSTER_X86_MEMORY_EFFECT_BIT_STRING) == 0 && bytes != 0;
        const int64_t first = record->displacement;
        const int64_t end = first + bytes;
        const int64_t protected_end = (int64_t)frame_size + 8 * (pushes + 1);
        result = fixed && (end <= frame_size || first >= protected_end);
    }
    return result;
}

static UnwindError unwind_tier0(const Tier0Code* code, const uint32_t* final_offsets, uint32_t size, UnwindFunction* output)
{
    UnwindError error = UNWIND_OK;
    UnwindFunction built = {
        .size = size,
    };
    uint32_t ends[BUSTER_ARRAY_LENGTH(built.offsets)] = { 0 };
    uint32_t begin = 0;
    uint32_t pushes = 0;
    uint32_t next_saved = 0;
    uint64_t saved_registers = 0;
    uint64_t nonvolatile = 0;
    for (uint32_t r = 0; r < BUSTER_ARRAY_LENGTH(unwind_tier0_saved_registers); r += 1)
    {
        nonvolatile |= BUSTER_X86_RESOURCE_GPR(unwind_tier0_saved_registers[r]);
    }
    if (code == 0 || final_offsets == 0 || output == 0 || code->error != TIER0_OK || code->records == 0 || code->count == 0 ||
        size == 0 || code->count > size || code->branch_count > code->count ||
        (code->branch_count != 0 && (code->branches == 0 || code->targets == 0)) || final_offsets[0] != 0)
    {
        error = UNWIND_ERROR_INVALID;
    }
    while (error == UNWIND_OK && begin < code->count && code->records[begin].form == X86_FORM_PUSH_R64)
    {
        const X86Instruction* record = &code->records[begin];
        uint32_t save = next_saved;
        while (save < BUSTER_ARRAY_LENGTH(unwind_tier0_saved_registers) && unwind_tier0_saved_registers[save] != record->rm)
        {
            save += 1;
        }
        if (save == BUSTER_ARRAY_LENGTH(unwind_tier0_saved_registers) || record->mode != BUSTER_X86_REGISTER_DIRECT)
        {
            error = UNWIND_ERROR_UNSUPPORTED;
        }
        else
        {
            built.saved |= (uint8_t)(1u << save);
            saved_registers |= BUSTER_X86_RESOURCE_GPR(record->rm);
            next_saved = save + 1;
            pushes += 1;
            begin += 1;
            ends[built.event_count] = begin;
            built.event_count += 1;
        }
    }
    if (error == UNWIND_OK && begin < code->count && unwind_tier0_adjustment(&code->records[begin], true, &built.frame_size))
    {
        begin += 1;
        ends[built.event_count] = begin;
        built.event_count += 1;
    }
    const uint32_t suffix = pushes + (built.frame_size != 0 ? 1 : 0) + 1;
    uint32_t epilogue = 0;
    if (error == UNWIND_OK)
    {
        if (suffix > code->count - begin || !unwind_tier0_end(&code->records[code->count - 1], pushes == 0 && built.frame_size == 0, code->return_pop_slots))
        {
            error = UNWIND_ERROR_UNSUPPORTED;
        }
        else
        {
            epilogue = code->count - suffix;
        }
    }
    uint32_t restore = epilogue;
    if (error == UNWIND_OK && built.frame_size != 0)
    {
        uint32_t amount = 0;
        if (!unwind_tier0_adjustment(&code->records[restore], false, &amount) || amount != built.frame_size)
        {
            error = UNWIND_ERROR_UNSUPPORTED;
        }
        else
        {
            restore += 1;
            ends[built.event_count] = restore;
            built.event_count += 1;
        }
    }
    for (uint32_t r = BUSTER_ARRAY_LENGTH(unwind_tier0_saved_registers); error == UNWIND_OK && r > 0; r -= 1)
    {
        if ((built.saved & (1u << (r - 1))) != 0)
        {
            const X86Instruction* record = &code->records[restore];
            if (record->form != X86_FORM_POP_R64 || record->mode != BUSTER_X86_REGISTER_DIRECT || record->rm != unwind_tier0_saved_registers[r - 1])
            {
                error = UNWIND_ERROR_UNSUPPORTED;
            }
            else
            {
                restore += 1;
                ends[built.event_count] = restore;
                built.event_count += 1;
            }
        }
    }
    // Prefix and suffix are bounded by fourteen frame events and the final RET (or UD2). The body's offset checks share
    // its effects pass below, so there is no additional whole-function validation walk.
    for (uint32_t i = 0; error == UNWIND_OK && i < begin; i += 1)
    {
        error = unwind_tier0_offset(code, final_offsets, size, i) ? UNWIND_OK : UNWIND_ERROR_INVALID;
    }
    for (uint32_t i = epilogue; error == UNWIND_OK && i < code->count; i += 1)
    {
        error = unwind_tier0_offset(code, final_offsets, size, i) ? UNWIND_OK : UNWIND_ERROR_INVALID;
    }
    uint32_t branch = 0;
    for (uint32_t first = begin; error == UNWIND_OK && first < epilogue;)
    {
        const uint32_t count = epilogue - first < BUSTER_UNWIND_TIER0_BATCH ? epilogue - first : BUSTER_UNWIND_TIER0_BATCH;
        uint64_t reads[BUSTER_UNWIND_TIER0_BATCH];
        uint64_t writes[BUSTER_UNWIND_TIER0_BATCH];
        x86_instructions_effects(code->records + first, count, reads, writes);
        for (uint32_t lane = 0; error == UNWIND_OK && lane < count; lane += 1)
        {
            const uint32_t i = first + lane;
            const X86Instruction* record = &code->records[i];
            const X86Effects* effects = x86_effects(record->form);
            const uint32_t control = x86_effects_control(effects);
            // A call: Tier 0's marked direct one, or its indirect one through a register (r11).
            const bool call = record->form == (X86_FORM_CALL_REL32 | BUSTER_X86_FORM_FIXUP) ||
                              (record->form == X86_FORM_CALL_RM64 && record->mode == BUSTER_X86_REGISTER_DIRECT && record->rm == X86_REGISTER_R11);
            const bool transfer = control == BUSTER_X86_CONTROL_JUMP || control == BUSTER_X86_CONTROL_BRANCH;
            const bool listed = branch < code->branch_count && code->branches[branch] == i;
            const uint64_t forbidden = (nonvolatile & ~saved_registers) | (call ? 0 : BUSTER_X86_RESOURCE_GPR(X86_REGISTER_RSP));
            if (!unwind_tier0_offset(code, final_offsets, size, i))
            {
                error = UNWIND_ERROR_INVALID;
            }
            else if (effects->operation == X86_OPERATION_NONE || (writes[lane] & forbidden) != 0 ||
                     (!call && (effects->memory & (BUSTER_X86_MEMORY_EFFECT_STACK_READ | BUSTER_X86_MEMORY_EFFECT_STACK_WRITE)) != 0) ||
                     (control != BUSTER_X86_CONTROL_NONE && !transfer && !(call && control == BUSTER_X86_CONTROL_CALL)) ||
                     listed != transfer || !unwind_tier0_store(record, effects, built.frame_size, pushes))
            {
                error = UNWIND_ERROR_UNSUPPORTED;
            }
            else if (transfer)
            {
                const uint32_t target = code->targets[branch];
                if (!unwind_tier0_branch(record->form) || target < begin || target > epilogue)
                {
                    error = UNWIND_ERROR_UNSUPPORTED;
                }
                branch += 1;
            }
        }
        first += count;
    }
    if (error == UNWIND_OK && branch != code->branch_count)
    {
        error = UNWIND_ERROR_UNSUPPORTED;
    }
    for (uint32_t event = 0; error == UNWIND_OK && event < built.event_count; event += 1)
    {
        built.offsets[event] = final_offsets[ends[event]];
    }
    if (error == UNWIND_OK)
    {
        *output = built;
    }
    return error;
}


// Whether a record is a push or a pop (`form`) of `reg`.
static bool unwind_tier0_stack(const X86Instruction* record, uint32_t form, uint8_t reg)
{
    return record->form == form && record->mode == BUSTER_X86_REGISTER_DIRECT && record->rm == reg;
}

// Whether a realigned frame's records after its reservation are Tier 0's (tier0_emit_prologue's): rsp rounded down to
// 2^`alignment_log2` (and rsp, -alignment: imm8 to 128 bytes), and with `base` rsp copied into r15 after it.
static bool unwind_tier0_realignment(const X86Instruction* records, uint32_t alignment_log2, bool base)
{
    const X86Instruction* realign = &records[0];
    const uint32_t form = alignment_log2 <= 7 ? X86_FORM_AND_RM64_IMM8 : X86_FORM_AND_RM64_IMM32;
    const bool rounds = realign->form == form && realign->mode == BUSTER_X86_REGISTER_DIRECT && realign->rm == X86_REGISTER_RSP &&
                        (int64_t)realign->immediate == -(int64_t)(UINT64_C(1) << alignment_log2);
    const X86Instruction* copy = base ? &records[1] : 0;
    const bool copies = copy == 0 || (copy->form == X86_FORM_MOV_RM64_R64 && copy->reg == X86_REGISTER_RSP && copy->rm == X86_REGISTER_R15 &&
                                      copy->mode == BUSTER_X86_REGISTER_DIRECT);
    return rounds && copies;
}

// Whether `records` (`available` of them) begin with a probed prologue's records (#177): with `realignment` a realigned
// frame's rounding (tier0_emit_realignment's, with its base's mov), and otherwise a probed reservation of the frame's
// size (tier0_emit_probed_reservation's), made again here from the frame (`probe`, `size`, `alignment_log2` and `base`):
// each the same, but a branch, which branch sizing may have widened to its rel32 form (its rel8's next) and given its
// displacement. `*moved`, for a reservation, is the index of its last record that moves rsp, at whose end the whole
// reservation is made.
static bool unwind_tier0_probes(const X86Instruction* records, uint32_t available, bool realignment, bool probe, uint32_t size, uint32_t alignment_log2, bool base,
                                uint32_t* moved)
{
    X86Instruction expected[BUSTER_TIER0_PROBE_ALIGN_RECORDS + 1];
    uint32_t branches[2];
    uint32_t targets[2];
    Tier0Writer writer = { expected, 0, 0, 0, branches, targets, 0, 0, 0 };
    Tier0Frame frame;
    memset(&frame, 0, sizeof(frame));
    frame.probe = probe;
    frame.size = size;
    frame.alignment_log2 = (uint8_t)alignment_log2;
    frame.based = base;
    if (realignment)
    {
        tier0_emit_realignment(&frame, &writer);
    }
    else
    {
        tier0_emit_probed_reservation(size, &writer);
    }
    bool same = writer.count <= available;
    for (uint32_t k = 0; same && k < writer.count; k += 1)
    {
        const bool branch = (writer.branch_count > 0 && branches[0] == k) || (writer.branch_count > 1 && branches[1] == k);
        const uint16_t form = records[k].form;
        same = branch ? (form == expected[k].form || form == expected[k].form + 1) && records[k].mode == BUSTER_X86_REGISTER_DIRECT
                      : memcmp(&records[k], &expected[k], sizeof(X86Instruction)) == 0;
    }
    const uint32_t pages = size & ~(BUSTER_TIER0_PAGE_BYTES - 1);
    *moved = size != pages ? writer.count - BUSTER_TIER0_PROBE_REMAINDER_RECORDS : BUSTER_TIER0_PROBE_LOOP_RECORDS - 1;
    return same;
}

// Whether a frame pointer's function's release, the record before its pops, is Tier 0's: rsp back from rbp, past the
// `pushes` after rbp's (a lea, or a mov without any).
static bool unwind_tier0_release(const X86Instruction* record, uint32_t pushes)
{
    const bool lea = record->form == X86_FORM_LEA_R64_M && record->reg == X86_REGISTER_RSP && record->rm == X86_REGISTER_RBP &&
                     record->mode == BUSTER_X86_MEMORY_BASE && record->displacement == -8 * (int32_t)pushes;
    const bool mov = record->form == X86_FORM_MOV_RM64_R64 && record->reg == X86_REGISTER_RBP && record->rm == X86_REGISTER_RSP &&
                     record->mode == BUSTER_X86_REGISTER_DIRECT && pushes == 0;
    return lea || mov;
}

// An extended Swift frame puts the context and the canonical saved rbp below the tagged frame pointer.
static bool unwind_tier0_swift_frame(const X86Instruction* records)
{
    const int32_t bytes = BUSTER_ABI_SWIFT_CONTEXT_FRAME_BYTES;
    const X86Instruction tag = tier0_instruction(X86_FORM_OR_RM8_IMM8, 0, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE,
                                                 bytes + BUSTER_ABI_SWIFT_CONTEXT_FRAME_TAG_BIT / 8, 1u << (BUSTER_ABI_SWIFT_CONTEXT_FRAME_TAG_BIT % 8));
    const X86Instruction frame = tier0_instruction(X86_FORM_LEA_R64_M, X86_REGISTER_RBP, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, bytes, 0);
    return unwind_tier0_stack(&records[1], X86_FORM_PUSH_R64, X86_REGISTER_R14) &&
           unwind_tier0_stack(&records[2], X86_FORM_PUSH_R64, X86_REGISTER_RBP) && memcmp(&records[3], &tag, sizeof(tag)) == 0 &&
           memcmp(&records[4], &frame, sizeof(frame)) == 0;
}

static bool unwind_tier0_swift_release(const X86Instruction* record)
{
    uint32_t adjustment = 0;
    return unwind_tier0_adjustment(record, false, &adjustment) && adjustment == BUSTER_ABI_SWIFT_CONTEXT_FRAME_BYTES;
}

// Recognize the complete post-teardown sequence that moves an async tail jump's return slot.
static uint32_t unwind_tier0_swift_tail(const Tier0Code* code, uint32_t jump, int32_t* delta)
{
    *delta = 0;
    uint32_t start = jump;
    if (code->return_pop_slots != 0 && code->records != NULL && jump >= 4 && jump < code->count)
    {
        const X86Instruction* records = code->records;
        uint32_t at = jump;
        uint32_t amount = 0;
        while (at > 0 && jump - at < BUSTER_TIER0_SWIFT_TAIL_HEAD / 16 &&
               x86_vex_canonical(records[at - 1]).form == X86_FORM_MOVUPS_XM_X)
        {
            at -= 1;
        }
        const uint32_t held = jump - at;
        const bool grow = held != 0 && at >= 3 && unwind_tier0_adjustment(&records[at - 2], true, &amount) && amount == 16 * held;
        const bool shrink = held == 0 && unwind_tier0_adjustment(&records[jump - 1], false, &amount) && amount % 16 == 0;
        if (grow || shrink)
        {
            start = grow ? at - 3 : jump - 4;
            const uint8_t scratch = records[start].reg;
            const X86Instruction load = tier0_instruction(X86_FORM_MOV_R64_RM64, scratch, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, 0, 0);
            const X86Instruction store = tier0_instruction(X86_FORM_MOV_RM64_R64, scratch, X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, shrink ? (int32_t)amount : 0, 0);
            const X86Instruction base = tier0_instruction(X86_FORM_MOV_R64_RM64, scratch, X86_REGISTER_RSP, BUSTER_X86_REGISTER_DIRECT, 0, 0);
            bool valid = (scratch == X86_REGISTER_RAX || scratch == X86_REGISTER_R10) && memcmp(&records[start], &load, sizeof(load)) == 0 && memcmp(&records[start + (grow ? 2 : 1)], &store, sizeof(store)) == 0 &&
                         (grow || memcmp(&records[start + 2], &base, sizeof(base)) == 0);
            for (uint32_t k = 0; valid && k < held; k += 1)
            {
                const X86Instruction expected = tier0_instruction(X86_FORM_MOVUPS_XM_X, (uint8_t)(8 + k), X86_REGISTER_RSP, BUSTER_X86_MEMORY_BASE, (int32_t)(8 + 16 * k), 0);
                const X86Instruction actual = x86_vex_canonical(records[at + k]);
                valid = memcmp(&expected, &actual, sizeof(expected)) == 0;
            }
            *delta = valid ? (grow ? -(int32_t)amount : (int32_t)amount) : 0;
            start = valid ? start : jump;
        }
    }
    return start;
}

// The descriptor of a function from the frame its producer published (Tier0Code.frame_saved, frame_size, frame_pointer,
// frame_alignment_log2 and frame_base, #395), with no pass over its body: tier0_emit_prologue's pushes (rbp's and its mov
// first with a frame pointer), reservation and realignment (a realigned frame's and of rsp, and its base's mov to r15)
// are the code's first records, and tier0_emit_epilogue's release, pops and ret its last, so that each transition is the
// end of a record known by its index, which this checks is the instruction it must be. The body keeps the frame, and
// moves rsp only with a frame pointer, whose CFA is rbp's: unwind_tier0 proves that for the functions it takes (the tests
// compare the two there), and this takes the producer's word for the others (a frame pointer, a computed goto's
// indirect jump). A realigned frame's and, like its reservation, is no transition: from rbp's mov on, the CFA is rbp's,
// whatever rsp does. Its work is constant per function, which is what makes the C driver's unwind tables cheap enough to
// have by default; scalar, since no column of many items is there to take in lanes. A frameless function may end in a
// ud2 rather than the ret (unwind_tier0_end): the terminal builtins' helper, a ud2 alone, whose FDE of no transitions
// lets an unwinder from its trap reach its caller. UNWIND_ERROR_INVALID for code or a frame its records can't be,
// UNWIND_ERROR_UNSUPPORTED for a prologue or epilogue that isn't the frame's and UNWIND_ERROR_LIMIT past the format's
// limits, each leaving the descriptor alone.
//
// A function with tail calls (Tier0Code.tail_records, #147's musttail) has, before each one's jump, tier0_emit_teardown's
// release and pops, the epilogue's, which are its transitions: their ends and the jump's go into `tails`, which has
// unwind_tier0_tail_room's room and which the descriptor then points at (UnwindFunction.tails), each record checked as
// the epilogue's are and the jump a direct jmp's or r11's. Without `tails`, such a function is UNWIND_ERROR_INVALID.
static UnwindError unwind_tier0_frame_tails(const Tier0Code* code, const uint32_t* final_offsets, uint32_t size, UnwindFunction* output, uint32_t* tails)
{
    UnwindError error = UNWIND_OK;
    const uint32_t saved = code != 0 ? code->frame_saved : 0;
    const uint32_t pushes = (uint32_t)__builtin_popcount(saved);
    const bool pointer = code != 0 && code->frame_pointer;
    const bool swift = code != 0 && code->frame_swift_async;
    const uint32_t swift_slots = swift ? BUSTER_ABI_SWIFT_CONTEXT_FRAME_SLOTS : 0;
    const uint32_t pointer_records = pointer ? 2 + swift_slots + swift : 0;
    const bool reserved = code != 0 && code->frame_size != 0 && !pointer;
    const uint32_t alignment_log2 = code != 0 ? code->frame_alignment_log2 : 0;
    const bool base = code != 0 && code->frame_base;
    // An open frame (Tier0Code.frame_open, Tier 1's) has no epilogue at the end: each of its returns is a tail's.
    const bool open = code != 0 && code->frame_open;
    // A probed prologue's reservation and realignment (#177, Tier0Code.frame_probe): their records' counts, Tier 0's.
    const bool probe = code != 0 && code->frame_probe;
    const bool moves = code != 0 && code->frame_moves;
    const uint32_t frame_size = code != 0 ? code->frame_size : 0;
    const bool probed = tier0_probes_reservation(probe, frame_size, alignment_log2, moves);
    const uint32_t reservation = tier0_reservation_records(probe, frame_size, alignment_log2, moves);
    // An eh_return function's (Tier0Code.frame_eh_return, #148): rdx and rax pushed after the others, no transitions (its
    // emission's rows describe their saves, emitted_from_tier0), which its epilogue steps over, and its tails
    // __builtin_eh_return's, which pop them first and set rsp from rcx before the jump through r11, or musttail calls',
    // which step over them as the epilogue does. It has a frame pointer, so a probed reservation after its pushes (#177)
    // is no transition either.
    const bool eh = code != 0 && code->frame_eh_return;
    const uint32_t eh_pushes = eh ? 2 : 0;
    // A preserving function's (#147, Tier0Code.frame_preserved): its general registers pushed after the others, in their
    // numbers' order, and popped first, after the release; then its block of vector and mask registers reserved below
    // them (`block` bytes) and each stored (`stores`), before the frame's reservation; with a frame pointer, none of them a
    // transition (their saves' rows are emitted_tier0_preserve_rows'). The block's loads come before the epilogue's
    // release, the body's to the CFA.
    const uint32_t preserved = code != 0 ? code->frame_preserved : 0;
    const uint32_t kept = (uint32_t)__builtin_popcount(preserved);
    const uint32_t block = code != 0 ? tier0_preserve_block_bytes(code->frame_preserve_vectors, code->frame_preserve_vector_bytes, code->frame_preserve_mask_bytes) : 0;
    const uint32_t stores = code != 0 ? tier0_preserve_moves(code->frame_preserve_vectors, code->frame_preserve_mask_bytes) : 0;
    const uint32_t blocked = block != 0 ? 1 + stores : 0;
    // The prologue's records, and the epilogue's: its teardown, from its release (a frame pointer's lea or mov, which is
    // no transition), and its ret.
    const uint32_t realignment = tier0_realignment_records(probe, alignment_log2) + (base ? 1 : 0);
    const uint32_t prologue = (pointer ? pointer_records + pushes + eh_pushes + kept + blocked + reservation + realignment : pushes + (reserved ? reservation : 0));
    const uint32_t teardown = pointer ? 1 + kept + pushes + 1 + swift : pushes + (reserved ? 1 : 0);
    // An interrupt service routine's (#147, Tier0Code.frame_interrupt): a preserving frame's, whose ret is iretq, after
    // the error code's add where it has one, no transition of the fixed shape (emitted_tier0_interrupt_rows).
    const uint32_t interrupt = code != 0 ? code->frame_interrupt : 0;
    const uint32_t stepped = interrupt == BUSTER_TIER0_INTERRUPT_ERROR_CODE ? 1 : 0;
    const uint32_t epilogue = open ? 0 : teardown + stepped + 1;
    // A realigned frame has a frame pointer, 16 bytes' alignment at least (past them for its objects, or 16 bytes' for a
    // force_align_arg_pointer function's, #1447, Tier0Function.realign_stack) and within an and's immediate, and its base
    // is r15, one of its pushes.
    const bool realigned = alignment_log2 == 0 ? !base : pointer && alignment_log2 >= 4 && alignment_log2 <= 31 && (!base || (saved & (1u << BUSTER_TIER0_SAVED_R15)) != 0);
    // Without final offsets, each transition's position is its record boundary (the record after it's index), as
    // tier0_frame_events anchors them before branch sizing: `size` is then the record count.
    if (code == 0 || output == 0 || code->error != TIER0_OK || code->records == 0 || code->count == 0 || saved >= 64 || (eh && (!pointer || open)) ||
        ((preserved != 0 || block != 0) && (!pointer || open || eh || code->tail_count != 0 || (preserved & ~UNWIND_TIER0_PRESERVABLE) != 0)) ||
        (interrupt != 0 && (interrupt > BUSTER_TIER0_INTERRUPT_ERROR_CODE || (preserved == 0 && block == 0))) ||
        (pointer && (saved & 2) != 0) || (swift && (!pointer || final_offsets != 0)) || !realigned || prologue + epilogue + (block != 0 ? stores : 0) > code->count || size == 0 || (final_offsets != 0 && final_offsets[0] != 0) ||
        (final_offsets == 0 && size != code->count))
    {
        error = UNWIND_ERROR_INVALID;
    }
    else if (size > INT32_MAX || code->frame_size > INT32_MAX)
    {
        error = UNWIND_ERROR_LIMIT;
    }
    // A frameless function's rules are the CIE's throughout, open or not, and it has no transitions to remember.
    UnwindFunction built = {
        .size = size,
        .saved = (uint8_t)saved,
        .pointer = pointer ? 1 : 0,
        .open = open && teardown != 0 ? 1 : 0,
        .frame_size = reserved ? code->frame_size : 0,
    };
    // Each transition's record, in order; its end is the next record's offset (or the size, for none past the ret).
    uint32_t events[BUSTER_UNWIND_EVENTS];
    uint32_t count = 0;
    const X86Instruction* records = error == UNWIND_OK ? code->records : 0;
    if (records != 0 && pointer)
    {
        const bool sets = swift ? unwind_tier0_swift_frame(records) :
                          records[1].form == X86_FORM_MOV_RM64_R64 && records[1].reg == X86_REGISTER_RSP && records[1].rm == X86_REGISTER_RBP &&
                          records[1].mode == BUSTER_X86_REGISTER_DIRECT;
        error = unwind_tier0_stack(&records[0], X86_FORM_PUSH_R64, X86_REGISTER_RBP) && sets ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
        events[count++] = 0;
        events[count++] = pointer_records - 1;
    }
    uint32_t at = pointer_records;
    // Each kept register's push, in its bit's order, the set bits alone: `saved` is under 64, its bits
    // unwind_tier0_saved_registers' six, and `preserved` within UNWIND_TIER0_PRESERVABLE, both checked above.
    for (uint32_t bits = records != 0 ? saved : 0; error == UNWIND_OK && bits != 0; bits &= bits - 1)
    {
        error = unwind_tier0_stack(&records[at], X86_FORM_PUSH_R64, unwind_tier0_saved_registers[__builtin_ctz(bits)]) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
        events[count++] = at;
        at += 1;
    }
    if (records != 0 && error == UNWIND_OK && eh)
    {
        error = unwind_tier0_stack(&records[at], X86_FORM_PUSH_R64, X86_REGISTER_RDX) && unwind_tier0_stack(&records[at + 1], X86_FORM_PUSH_R64, X86_REGISTER_RAX) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
        at += 2;
    }
    for (uint32_t bits = records != 0 ? preserved : 0; error == UNWIND_OK && bits != 0; bits &= bits - 1)
    {
        error = unwind_tier0_stack(&records[at], X86_FORM_PUSH_R64, (uint8_t)__builtin_ctz(bits)) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
        at += 1;
    }
    if (records != 0 && error == UNWIND_OK && block != 0)
    {
        // The block's sub, then its stores, and its loads right before the epilogue's release: each the very record
        // tier0_emit_preserve writes, whole, so that a decorated (an opmask's partial) or otherwise different move isn't
        // described as the register's save or reload.
        uint32_t amount = 0;
        error = unwind_tier0_adjustment(&records[at], true, &amount) && amount == block ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
        const int32_t start = -(int32_t)(8 * (pushes + kept + swift_slots) + block);
        const uint32_t loads = code->count - epilogue - stores;
        for (uint32_t k = 0; error == UNWIND_OK && k < stores; k += 1)
        {
            const X86Instruction store = tier0_preserve_move(code->frame_preserve_vectors, code->frame_preserve_vector_bytes, code->frame_preserve_mask_bytes, start, k, true);
            const X86Instruction load = tier0_preserve_move(code->frame_preserve_vectors, code->frame_preserve_vector_bytes, code->frame_preserve_mask_bytes, start, k, false);
            error = memcmp(&records[at + 1 + k], &store, sizeof(store)) == 0 && memcmp(&records[loads + k], &load, sizeof(load)) == 0 ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
        }
        at += blocked;
    }
    uint32_t amount = 0;
    if (records != 0 && error == UNWIND_OK && code->frame_size != 0)
    {
        // A probed reservation (#177) is made whole at its last record that moves rsp; its loop's CFA in r11, which no
        // fixed shape has, is the frame events' (emitted_from_tier0's).
        uint32_t moved = 0;
        error = probed ? (unwind_tier0_probes(&records[at], code->count - at, false, probe, frame_size, alignment_log2, base, &moved) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED)
                       : (unwind_tier0_adjustment(&records[at], true, &amount) && amount == code->frame_size ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED);
        if (reserved)
        {
            events[count++] = at + moved;
        }
        at += reservation;
    }
    if (records != 0 && error == UNWIND_OK && alignment_log2 != 0)
    {
        uint32_t moved = 0;
        error = probe ? (unwind_tier0_probes(&records[at], code->count - at, true, probe, frame_size, alignment_log2, base, &moved) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED)
                      : (unwind_tier0_realignment(&records[at], alignment_log2, base) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED);
    }
    // The epilogue, from its release.
    at = code != 0 ? code->count - epilogue : 0;
    if (records != 0 && error == UNWIND_OK && !open && (pointer || reserved))
    {
        error = pointer ? (unwind_tier0_release(&records[at], pushes + kept + swift_slots) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED)
                        : (unwind_tier0_adjustment(&records[at], false, &amount) && amount == code->frame_size ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED);
        if (reserved)
        {
            events[count++] = at;
        }
        at += 1;
    }
    // The pops, in the pushes' reverse order: each kept register's highest bit first.
    for (uint32_t bits = records != 0 ? preserved : 0; error == UNWIND_OK && bits != 0; bits &= ~(1u << (31 - __builtin_clz(bits))))
    {
        error = unwind_tier0_stack(&records[at], X86_FORM_POP_R64, (uint8_t)(31 - __builtin_clz(bits))) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
        at += 1;
    }
    for (uint32_t bits = records != 0 && !open ? saved : 0; error == UNWIND_OK && bits != 0; bits &= ~(1u << (31 - __builtin_clz(bits))))
    {
        error = unwind_tier0_stack(&records[at], X86_FORM_POP_R64, unwind_tier0_saved_registers[31 - __builtin_clz(bits)]) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
        events[count++] = at;
        at += 1;
    }
    if (records != 0 && error == UNWIND_OK && !open && pointer)
    {
        error = unwind_tier0_stack(&records[at], X86_FORM_POP_R64, X86_REGISTER_RBP) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
        events[count++] = at;
        at += 1;
        if (error == UNWIND_OK && swift)
        {
            error = unwind_tier0_swift_release(&records[at++]) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
        }
    }
    if (records != 0 && error == UNWIND_OK && stepped != 0)
    {
        // An interrupt service routine's add over its error code.
        uint32_t stepped_bytes = 0;
        error = unwind_tier0_adjustment(&records[at], false, &stepped_bytes) && stepped_bytes == 8 ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
        at += 1;
    }
    const bool frameless = saved == 0 && !pointer && code != 0 && code->frame_size == 0;
    const bool ended = records != 0 && at == code->count - 1 &&
                       (interrupt != 0 ? records[at].form == X86_FORM_IRETQ : unwind_tier0_end(&records[at], frameless, code->return_pop_slots));
    error = records != 0 && error == UNWIND_OK && !open && !ended ? UNWIND_ERROR_UNSUPPORTED : error;
    // An open frame's last record is no epilogue's ret: one that is would be its epilogue, read as the body's.
    error = records != 0 && error == UNWIND_OK && open && unwind_tier0_end(&records[code->count - 1], false, code->return_pop_slots) ? UNWIND_ERROR_UNSUPPORTED : error;
    // The transitions' ends, each after the one before and before the ret's end, as branch sizing's offsets have them.
    uint32_t previous = 0;
    for (uint32_t event = 0; error == UNWIND_OK && event < count; event += 1)
    {
        const uint32_t end = final_offsets != 0 ? final_offsets[events[event] + 1] : events[event] + 1;
        error = end > previous && end < size ? UNWIND_OK : UNWIND_ERROR_INVALID;
        built.offsets[event] = end;
        previous = end;
    }
    built.event_count = (uint8_t)count;
    // The tail calls' teardowns and jumps, in order between the prologue's records and the epilogue's, each after the one
    // before; their transitions' ends between the prologue's last and the epilogue's first (or the size).
    const uint32_t tail_count = code != 0 && error == UNWIND_OK ? code->tail_count : 0;
    error = tail_count != 0 && (tails == 0 || code->tail_records == 0) ? UNWIND_ERROR_INVALID : error;
    const uint32_t opening = pointer ? 2 + pushes : pushes + (reserved ? 1 : 0);
    previous = opening != 0 && error == UNWIND_OK ? built.offsets[opening - 1] : 0;
    const uint32_t bound = count > opening ? built.offsets[opening] : size;
    uint32_t next = prologue;
    uint32_t written = 0;
    for (uint32_t tail = 0; error == UNWIND_OK && tail < tail_count; tail += 1)
    {
        const uint32_t jump = code->tail_records[tail];
        // An eh_return's teardown has rax's and rdx's pops after its release, and rsp's mov from rcx before its jump; and
        // before the release, rcx the CFA plus the offset, lea rcx, [rbp + rcx + 16] (#1420's review). A musttail call's
        // in an eh_return function (#148), whose jump has rbp's pop before it, steps over them as the epilogue does.
        const bool unwinding = eh && jump > 0 && jump < code->count && records != 0 && records[jump - 1].form == X86_FORM_MOV_RM64_R64 &&
                               records[jump - 1].reg == X86_REGISTER_RCX && records[jump - 1].rm == X86_REGISTER_RSP;
        int32_t delta = 0;
        const uint32_t release = unwind_tier0_swift_tail(code, jump, &delta);
        const uint32_t torn = teardown + (unwinding ? eh_pushes + 1 : 0);
        error = release >= next && release - next >= torn + (unwinding ? 1 : 0) && jump < code->count - epilogue ? UNWIND_OK : UNWIND_ERROR_INVALID;
        uint32_t record = error == UNWIND_OK ? release - torn : 0;
        const X86Instruction* cfa = error == UNWIND_OK && unwinding ? &records[record - 1] : 0;
        error = cfa == 0 || (cfa->form == X86_FORM_LEA_R64_M && cfa->reg == X86_REGISTER_RCX && cfa->rm == X86_REGISTER_RBP && cfa->index == X86_REGISTER_RCX &&
                             cfa->mode == BUSTER_X86_MEMORY_BASE_INDEX(0) && cfa->displacement == 16) ? error : UNWIND_ERROR_UNSUPPORTED;
        uint32_t ends[BUSTER_UNWIND_EVENTS];
        uint32_t ended = 0;
        if (error == UNWIND_OK && (pointer || reserved))
        {
            uint32_t amount = 0;
            error = pointer ? (unwind_tier0_release(&records[record], pushes + swift_slots + (unwinding ? eh_pushes : 0)) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED)
                            : (unwind_tier0_adjustment(&records[record], false, &amount) && amount == code->frame_size ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED);
            if (reserved)
            {
                ends[ended++] = record;
            }
            record += 1;
        }
        if (error == UNWIND_OK && unwinding)
        {
            error = unwind_tier0_stack(&records[record], X86_FORM_POP_R64, X86_REGISTER_RAX) && unwind_tier0_stack(&records[record + 1], X86_FORM_POP_R64, X86_REGISTER_RDX)
                        ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
            record += 2;
        }
        for (uint32_t bits = saved; error == UNWIND_OK && bits != 0; bits &= ~(1u << (31 - __builtin_clz(bits))))
        {
            error = unwind_tier0_stack(&records[record], X86_FORM_POP_R64, unwind_tier0_saved_registers[31 - __builtin_clz(bits)]) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
            ends[ended++] = record;
            record += 1;
        }
        if (error == UNWIND_OK && pointer)
        {
            error = unwind_tier0_stack(&records[record], X86_FORM_POP_R64, X86_REGISTER_RBP) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
            ends[ended++] = record;
            record += 1;
            if (error == UNWIND_OK && swift)
            {
                error = unwind_tier0_swift_release(&records[record++]) ? UNWIND_OK : UNWIND_ERROR_UNSUPPORTED;
            }
        }
        // An eh_return's rsp, from rcx.
        const X86Instruction* setting = error == UNWIND_OK && unwinding ? &records[record] : 0;
        error = setting == 0 || (setting->form == X86_FORM_MOV_RM64_R64 && setting->reg == X86_REGISTER_RCX && setting->rm == X86_REGISTER_RSP &&
                                 setting->mode == BUSTER_X86_REGISTER_DIRECT) ? error : UNWIND_ERROR_UNSUPPORTED;
        // The jump: tier0_emit_tail's direct one, whose fixup is a call's, or through r11 (an eh_return's alone); or an early
        // return's ret.
        const X86Instruction* jumping = error == UNWIND_OK ? &records[jump] : 0;
        const bool through = jumping != 0 && jumping->form == X86_FORM_JMP_RM64 && jumping->mode == BUSTER_X86_REGISTER_DIRECT && jumping->rm == X86_REGISTER_R11;
        error = jumping != 0 && (through || (!unwinding && (jumping->form == (X86_FORM_JMP_REL32 | BUSTER_X86_FORM_FIXUP) || unwind_tier0_end(jumping, false, code->return_pop_slots)))) ? UNWIND_OK :
                error == UNWIND_OK ? UNWIND_ERROR_UNSUPPORTED : error;
        ends[ended++] = jump;
        for (uint32_t event = 0; error == UNWIND_OK && event < ended; event += 1)
        {
            const uint32_t end = final_offsets != 0 ? final_offsets[ends[event] + 1] : ends[event] + 1;
            error = end > previous && end < bound ? UNWIND_OK : UNWIND_ERROR_INVALID;
            tails[written] = end;
            written += 1;
            previous = end;
        }
        next = jump + 1;
    }
    built.tail_count = error == UNWIND_OK ? tail_count : 0;
    built.tails = error == UNWIND_OK && tail_count != 0 ? tails : 0;
    if (error == UNWIND_OK)
    {
        *output = built;
    }
    return error;
}

// The room unwind_tier0_frame_tails's `tails` needs for `code`: each tail call's transitions (the epilogue's) and its
// jump's end.
static uint64_t unwind_tier0_tail_room(const Tier0Code* code)
{
    const uint32_t pushes = (uint32_t)__builtin_popcount(code->frame_saved);
    const uint32_t per = (code->frame_pointer ? pushes + 1 : pushes + (code->frame_size != 0 ? 1 : 0)) + 1;
    return (uint64_t)code->tail_count * per;
}

// unwind_tier0_frame_tails of a function without tail calls, as every reader but the C driver's emission has them.
static UnwindError unwind_tier0_frame(const Tier0Code* code, const uint32_t* final_offsets, uint32_t size, UnwindFunction* output)
{
    return unwind_tier0_frame_tails(code, final_offsets, size, output, 0);
}

