// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Native fixed-frame unwind descriptions (#88). The producer proves an ordered subset of six pushes, an optional
// fixed allocation, its matching release and reverse pops (and the same release and pops before each tail call's jump,
// #147), and supplies their instruction-end PCs after branch sizing.
// A function with a frame pointer (UnwindFunction.pointer, #395) pushes rbp and points it at the push first, then an
// ordered subset of the other five, and its frame and anything its body allocates are below them, so its CFA is rbp's
// until its last pop, rbp's, whatever rsp does. unwind_write consumes that trusted description; unwind_check is the
// separate diagnostic boundary. No instruction bytes, typed nodes or source rows are inspected here. Initialize once
// before concurrent readers use the tables.
//
// Each function gets its own eight-byte-aligned CIE/FDE pair: version 1, zR, code alignment 1, data alignment -8 and
// pcrel sdata4 addresses. locations[i] names the zero initial-location field for a Link PC32 relocation with addend 0.
// A pair begins BUSTER_UNWIND_LOCATION bytes before that field and ends at the next pair or output.size. Keep pairs
// separate as EH_FRAME atoms for function ownership and the native indexer's bounded CIE walk. With UnwindOutput.shared
// (#395), the batch is one CIE and the FDEs that point back to it, as a compiler's .eh_frame is and its linkers' fast
// paths take it: the CIE first, each FDE BUSTER_UNWIND_FDE_LOCATION bytes before its field, to the next FDE or the end;
// keep the whole batch as one EH_FRAME atom (an object's .eh_frame holds its atoms as one section, whose CIEs a linker's
// walk would otherwise count by the function). No terminator is added.
//
// The writer gathers eight descriptors, forms their CFA ULEBs and shape indices in lanes, then expands original
// templates of FDEs with byte permutations. Fourteen PC deltas and their smallest-form opcodes, the FDE length,
// function range, CIE pointer and five CFA bytes are the holes. Byte compaction drops each advance's unused operand
// bytes; the CIE is the same bytes for every function (unwind_cie). A function with a frame pointer has templates of
// its own; one with tail calls (#147's musttail) or open (#177) is written in parts (unwind_function_parts, #3454):
// its template through the prologue, a template of as many tail calls as 64 bytes and sixteen events hold for each
// such step of them, and its template's epilogue unless it is open. Until #3454 a writer of one CFI instruction at a
// time wrote those lanes; test-unwind keeps its bytes frozen and checks them against the row writer's. The row-program
// writer packs CFI opcodes and their LEB operands, retaining ordered CFA state.
// Neither inputs nor outputs need
// padding; masked tails touch only their slices. Input, byte output and location output must be disjoint. Output
// sizes and every representability limit are checked before stores. CAPACITY publishes the required size but
// preserves bytes/locations; other errors preserve the output descriptor too. Empty batches need no byte or location
// storage.
//
// The encodings are format facts from DWARF call-frame instructions and the AMD64 .eh_frame convention. These
// templates and writers are original; no external implementation is included.

#include "baked.h"

#define BUSTER_UNWIND_EVENTS 14
#define BUSTER_UNWIND_SAVED 6
#define BUSTER_UNWIND_CIE_BYTES 40
// The augmented CIE's bytes (#4701): zPLR, its personality (indirect pcrel sdata4) and LSDA/FDE encodings, the
// plain CIE's initial instructions, and nops to eight bytes. Only with UnwindOutput.augmented, a shared batch's.
#define BUSTER_UNWIND_AUG_CIE_BYTES 48
#define BUSTER_UNWIND_AUG_PERSONALITY 19
// An FDE's initial location field, from its start (past its length and its CIE pointer), and a pair's, from its CIE's.
#define BUSTER_UNWIND_FDE_LOCATION 8
#define BUSTER_UNWIND_LOCATION (BUSTER_UNWIND_CIE_BYTES + BUSTER_UNWIND_FDE_LOCATION)
#define BUSTER_UNWIND_PAIR_MIN 64
#define BUSTER_UNWIND_TEMPLATE_BYTES 192
#define BUSTER_UNWIND_SHAPE_WIDTHS 6
// A template per mask of saves and width of the allocation's CFA ULEB, then one per mask of a frame pointer's other saves.
#define BUSTER_UNWIND_SHAPE_POINTERS (64 * BUSTER_UNWIND_SHAPE_WIDTHS)
#define BUSTER_UNWIND_SHAPES (BUSTER_UNWIND_SHAPE_POINTERS + 64)
// A tail call's templates: a mask of saves with and without an allocation, then a frame pointer's other saves.
#define BUSTER_UNWIND_TAIL_SHAPES (64 * 2 + 64)
#define BUSTER_UNWIND_BATCH 8
// A batch lane's shape has this bit when its FDE is written in parts (a frame pointer's prologue, tail calls or no
// epilogue: unwind_function_parts), and is BUSTER_UNWIND_SHAPE_ROWS when its function is a row program.
#define BUSTER_UNWIND_SHAPE_PARTS 0x8000u
#define BUSTER_UNWIND_SHAPE_ROWS 0xffffu

// A function's frame: its size, its allocation and the instruction-end PCs of its transitions, in order. Without a
// frame pointer: each push of `saved`'s registers, the allocation, its release and each pop, the allocation's two
// events only when frame_size isn't 0 (2n + 2 or 2n events). With one (`pointer`, saved without RBP's bit and frame_size
// 0, which no transition moves): rbp's push, its mov from rsp, each other push, each pop and rbp's pop (2n + 3).
//
// Its tail calls (#147's musttail), `tail_count` of them, 0 for none: each one's teardown, the epilogue's release and
// pops (with a frame pointer, rbp's last) before a jump to its callee rather than the ret, somewhere in its body, after
// which the body's frame holds again. `tails` has, for each in order, the instruction-end PCs of its teardown's
// transitions as the epilogue's are (without a frame pointer the release, when frame_size isn't 0, and each pop; with
// one each pop and rbp's) and of its jump: unwind_tail_events of them each, all after the prologue's last transition
// and before the epilogue's first (or the size). Their CFI remembers the body's rules before the teardown and restores
// them after the jump (DW_CFA_remember_state and DW_CFA_restore_state); such a function's FDE is written in parts.
// A tail's jump may be a ret too: an early return's epilogue, Tier 1's (#177), is the same teardown and leaves the same
// rules behind it.
//
// An `open` function (1; 0 otherwise) has no epilogue at its end: its code ends elsewhere than its epilogue's ret (a
// loop's latch, a call that doesn't return, a trap), so its events are the prologue's alone (n + 1 or n, and with a
// frame pointer n + 2), the body's rules hold to its end, and each of its returns is a tail. Its FDE is written in
// parts too.
//
// A row program (#1056: `open` BUSTER_UNWIND_ROWS) is the general form: `row_count` resolved frame rows
// (emission_metadata.c's EmissionFrameRow, the producers' frame events at their final offsets), whose offsets don't
// decrease and are less than the size, written by the row writer as call-frame instructions in their order
// (unwind_rows). Its saved, frame_size, offsets, event_count, pointer and tail_count are 0. For a fixed shape's
// rows (unwind_function_rows) its bytes are the fixed descriptor's exactly, which test-unwind checks for every shape it
// writes; unwind_rows_function lowers rows to the fixed descriptor where they are its simple shape, which the
// templates take, and otherwise to a row program. A shape the fixed descriptor can't describe (a probe loop's CFA in
// another register, #1056's) is a row program only.
#define BUSTER_UNWIND_ROWS 2
typedef struct UnwindFunction UnwindFunction;
struct UnwindFunction
{
    uint32_t size;
    uint32_t frame_size;
    uint32_t offsets[BUSTER_UNWIND_EVENTS];
    uint8_t saved;
    uint8_t event_count;
    uint8_t pointer;
    uint8_t open;
    uint32_t tail_count;
    const uint32_t* tails;
    const EmissionFrameRow* rows;
    uint32_t row_count;
    uint32_t row_reserved;
    // An LSDA pointer in the FDE's augmentation (#4701): a row program only, in an augmented batch
    // (UnwindOutput.augmented); its location goes to lsda_locations. 0 for every other function.
    uint8_t lsda;
};

typedef enum UnwindError
{
    UNWIND_OK,
    UNWIND_ERROR_INVALID,
    UNWIND_ERROR_UNSUPPORTED,
    UNWIND_ERROR_CAPACITY,
    UNWIND_ERROR_LIMIT,
} UnwindError;

typedef struct UnwindOutput UnwindOutput;
struct UnwindOutput
{
    uint8_t* bytes;
    uint64_t capacity;
    uint64_t size;
    uint32_t* locations;
    uint32_t location_capacity;
    // One CIE for the batch rather than one per function (see the file's comment).
    bool shared;
    // The batch's CIE augmented with a personality and LSDA encoding (#4701), shared batches only: its FDEs are
    // row programs with UnwindFunction.lsda, their LSDA fields' locations in lsda_locations (room for count,
    // where the batch has one), and personality_location the CIE's personality field's offset from the batch.
    bool augmented;
    uint32_t* lsda_locations;
    uint32_t lsda_capacity;
    uint32_t personality_location;
};

// Mask order is the producer's RBX, RBP, R12, R13, R14, R15. These are DWARF numbers, not encoder register numbers.
static const uint8_t unwind_registers[BUSTER_UNWIND_SAVED] = { 3, 6, 12, 13, 14, 15 };

static __attribute__((unused)) bool unwind_initialize(void);
static __attribute__((unused)) UnwindError unwind_check(const UnwindFunction* functions, uint32_t count);
static __attribute__((unused)) UnwindError unwind_write(const UnwindFunction* functions, uint32_t count, UnwindOutput* output);
static __attribute__((unused)) uint32_t unwind_function_rows(const UnwindFunction* function, EmissionFrameRow* rows, uint32_t capacity);
static __attribute__((unused)) uint32_t unwind_rows_canonical(EmissionFrameRow* rows, uint32_t count, uint32_t size);
static __attribute__((unused)) UnwindError unwind_rows_function(const EmissionFrameRow* rows, uint32_t count, uint32_t size, UnwindFunction* output);
static UnwindError unwind_rows_check(const UnwindFunction* function);

// The most states a row program's CFI remembers at once (DW_CFA_remember_state): the writer keeps each one's CFA.
#define BUSTER_UNWIND_ROW_STATES 16

// How many of a function's transitions its prologue makes (its pushes, and the allocation or rbp's push and mov): its
// offsets' first, before its tail calls' and its epilogue's.
static uint32_t unwind_prologue_events(const UnwindFunction* function)
{
    const uint32_t pushes = (uint32_t)__builtin_popcount(function->saved);
    return function->pointer != 0 ? 2 + pushes : pushes + (function->frame_size != 0 ? 1 : 0);
}

// A function's transitions: its prologue's, and unless it is open its epilogue's as many again (and rbp's pop).
static uint32_t unwind_events(const UnwindFunction* function)
{
    const uint32_t pushes = (uint32_t)__builtin_popcount(function->saved);
    const uint32_t prologue = unwind_prologue_events(function);
    return function->open != 0 ? prologue : function->pointer != 0 ? 2 * pushes + 3 : 2 * pushes + 2 * (function->frame_size != 0);
}

// The events of each of a function's tail calls (UnwindFunction.tails): its epilogue's transitions, and its jump's end.
static uint32_t unwind_tail_events(const UnwindFunction* function)
{
    const uint32_t pushes = (uint32_t)__builtin_popcount(function->saved);
    return (function->pointer != 0 ? pushes + 1 : pushes + (function->frame_size != 0 ? 1 : 0)) + 1;
}

// The checker is intentionally outside the trusted writer's hot path. Function ranges use signed four-byte FDE
// fields, and this producer's positive stack allocation is a signed immediate. Each transition precedes the final RET.
// A tail call's events are distinct PCs within the function, so that there are fewer tail calls than bytes.
static UnwindError unwind_check(const UnwindFunction* functions, uint32_t count)
{
    UnwindError result = count != 0 && functions == 0 ? UNWIND_ERROR_INVALID : UNWIND_OK;
    for (uint32_t i = 0; result == UNWIND_OK && i < count; i += 1)
    {
        const UnwindFunction* function = &functions[i];
        if (function->open == BUSTER_UNWIND_ROWS)
        {
            result = unwind_rows_check(function);
            continue;
        }
        const uint32_t events = unwind_events(function);
        // With a frame pointer, rbp is its push and the allocation moves no CFA: RBP's bit (1) and frame_size are 0.
        const bool pointer_valid = function->pointer == 0 || (function->pointer == 1 && (function->saved & 2) == 0 && function->frame_size == 0);
        const bool tails_valid = function->tail_count == 0 ? function->tails == 0 : function->tails != 0 && function->tail_count < function->size;
        if (function->size == 0 || function->saved >= 64 || function->open > 1 || function->event_count != events || !pointer_valid || !tails_valid || function->lsda != 0)
        {
            result = UNWIND_ERROR_INVALID;
        }
        else if (function->size > INT32_MAX || function->frame_size > INT32_MAX)
        {
            result = UNWIND_ERROR_LIMIT;
        }
        uint32_t previous = 0;
        for (uint32_t event = 0; result == UNWIND_OK && event < BUSTER_UNWIND_EVENTS; event += 1)
        {
            const uint32_t offset = function->offsets[event];
            if (event < events)
            {
                result = offset > previous && offset < function->size ? UNWIND_OK : UNWIND_ERROR_INVALID;
                previous = offset;
            }
            else if (offset != 0)
            {
                result = UNWIND_ERROR_INVALID;
            }
        }
        // The tail calls' events, in order, between the prologue's last and the epilogue's first.
        const uint32_t prologue = unwind_prologue_events(function);
        const uint64_t tail_events = result == UNWIND_OK ? (uint64_t)function->tail_count * unwind_tail_events(function) : 0;
        const uint32_t bound = events > prologue ? function->offsets[prologue] : function->size;
        previous = prologue != 0 ? function->offsets[prologue - 1] : 0;
        for (uint64_t event = 0; result == UNWIND_OK && event < tail_events; event += 1)
        {
            const uint32_t offset = function->tails[event];
            result = offset > previous && offset < bound ? UNWIND_OK : UNWIND_ERROR_INVALID;
            previous = offset;
        }
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// The row programs' cursor

typedef struct UnwindWriter UnwindWriter;
struct UnwindWriter
{
    uint8_t* bytes;
    uint64_t size;
};

// A writer without bytes measures: the row programs' sizes are their writer's (unwind_rows_bytes).
static void unwind_integer(UnwindWriter* writer, uint32_t value, uint32_t bytes)
{
    if (writer->bytes != 0)
    {
        memcpy(writer->bytes + writer->size, &value, bytes);
    }
    writer->size += bytes;
}

// ---------------------------------------------------------------------------------------------------------------------
// Row programs (#1056): resolved frame rows as call-frame instructions

// Whether a row program's rows are ones its writer encodes: known kinds, registers in the x86-64 namespace (but rsp's
// and the return address's rules, which the CFA and the CIE give), saved-register offsets that are multiples of the CIE's
// data alignment (8), a CFA offset that isn't negative, states remembered at most BUSTER_UNWIND_ROW_STATES deep and
// restored no more than remembered, and offsets that don't decrease and are less than the size.
static UnwindError unwind_rows_check(const UnwindFunction* function)
{
    // A program of no rows may cover no bytes: an empty naked function's (#1845), whose FDE has no range, as clang's.
    UnwindError result = (function->size == 0 && function->row_count != 0) || function->saved != 0 || function->frame_size != 0 || function->event_count != 0 || function->pointer != 0 ||
                                 function->tail_count != 0 || function->tails != 0 || function->lsda > 1 || (function->row_count != 0 && function->rows == 0) ? UNWIND_ERROR_INVALID : UNWIND_OK;
    result = result == UNWIND_OK && function->size > INT32_MAX ? UNWIND_ERROR_LIMIT : result;
    uint32_t previous = 0;
    uint32_t depth = 0;
    const EmissionFrameRow* rows = function->rows;
    const uint32_t row_count = function->row_count;
    for (uint32_t i = 0; result == UNWIND_OK && i < row_count; i += 1)
    {
        const EmissionFrameRow row = rows[i];
        result = row.offset >= previous && row.offset < function->size && row.reserved == 0 ? UNWIND_OK : UNWIND_ERROR_INVALID;
        const bool rule = row.reg < BUSTER_EMISSION_X86_REGISTERS && row.reg != BUSTER_EMISSION_X86_RSP && row.reg != BUSTER_EMISSION_X86_RETURN;
        // A vector or mask register's slot or caller's value (#147, a preserving frame's); DW_CFA_restore's one byte names
        // registers below 64 alone, and no rule copies one register into another here.
        const bool vector = emission_x86_saved_vector(row.reg);
        switch (row.kind)
        {
            case EMISSION_FRAME_CFA:
            {
                result = row.reg < 16 && row.value >= 0 ? result : UNWIND_ERROR_UNSUPPORTED;
            } break;
            case EMISSION_FRAME_CFA_OFFSET:
            {
                result = row.reg == 0 && row.value >= 0 ? result : UNWIND_ERROR_UNSUPPORTED;
            } break;
            case EMISSION_FRAME_OFFSET:
            {
                result = (rule || vector || row.reg == BUSTER_EMISSION_X86_RETURN) && (row.value & 7) == 0 ? result : UNWIND_ERROR_UNSUPPORTED;
            } break;
            case EMISSION_FRAME_REGISTER:
            {
                result = rule && row.value >= 0 && row.value < 16 ? result : UNWIND_ERROR_UNSUPPORTED;
            } break;
            case EMISSION_FRAME_RESTORE:
            {
                result = rule && row.value == 0 ? result : UNWIND_ERROR_UNSUPPORTED;
            } break;
            case EMISSION_FRAME_SAME_VALUE:
            case EMISSION_FRAME_UNDEFINED:
            {
                result = (rule || vector) && row.value == 0 ? result : UNWIND_ERROR_UNSUPPORTED;
            } break;
            case EMISSION_FRAME_REMEMBER_STATE:
            {
                result = row.reg == 0 && row.value == 0 && depth < BUSTER_UNWIND_ROW_STATES ? result : UNWIND_ERROR_UNSUPPORTED;
                depth += 1;
            } break;
            case EMISSION_FRAME_RESTORE_STATE:
            {
                result = row.reg == 0 && row.value == 0 && depth != 0 ? result : UNWIND_ERROR_INVALID;
                depth -= depth != 0 ? 1 : 0;
            } break;
            default:
            {
                result = UNWIND_ERROR_INVALID;
            } break;
        }
        previous = row.offset;
    }
    return result;
}

// Append a CFI opcode, its optional one-byte register, and a multi-byte LEB as a bounded store.
// CFA offsets and factored saved slots need at most nine groups. Move the first eight groups with PDEP
// and insert the ninth from its remaining bits. The width counts a sign bit for signed operands.
static void unwind_row_wide(UnwindWriter* writer, uint32_t prefix, uint32_t prefix_bytes, uint64_t value, uint64_t magnitude, bool signed_value)
{
    const uint32_t bits = 64u - (uint32_t)_lzcnt_u64(magnitude) + signed_value;
    const uint32_t leb_bytes = (bits + 6) / 7;
    const uint32_t count = prefix_bytes + leb_bytes;
    if (writer->bytes != 0)
    {
        const uint32_t shift = 8 * prefix_bytes;
        const uint64_t groups = _pdep_u64(value, UINT64_C(0x7f7f7f7f7f7f7f7f));
        const uint64_t continuing = _bzhi_u64(UINT64_C(0x8080808080808080), 8 * (leb_bytes - 1));
        const uint64_t encoded = groups | continuing;
        const uint64_t low = prefix | (encoded << shift);
        const uint64_t high = (encoded >> (64 - shift)) | (((value >> 56) & 0x7f) << shift);
        const __m128i packet = _mm_set_epi64x((int64_t)high, (int64_t)low);
        _mm_mask_storeu_epi8(writer->bytes + writer->size, (__mmask16)_bzhi_u32(0xffff, count), packet);
    }
    writer->size += count;
}

static inline void unwind_row_leb(UnwindWriter* writer, uint32_t prefix, uint32_t prefix_bytes, uint64_t value, bool signed_value)
{
    const uint64_t magnitude = signed_value && (int64_t)value < 0 ? ~value : value;
    if (magnitude < (signed_value ? 64u : 128u))
    {
        unwind_integer(writer, prefix | (((uint32_t)value & 0x7f) << (8 * prefix_bytes)), prefix_bytes + 1);
    }
    else
    {
        unwind_row_wide(writer, prefix, prefix_bytes, value, magnitude, signed_value);
    }
}

// A row program's FDE, pointing back to the CIE at `cie`: its rows in order, each change of offset an advance (always
// the smallest advance form, as the templates'), but a state's remembering, which takes no advance: the rules in force
// there are the ones in force since the last row, which are the ones to remember. A CFA's register or offset alone
// changes by DW_CFA_def_cfa_register or DW_CFA_def_cfa_offset, both by DW_CFA_def_cfa, as the templates change
// them; so the fixed shapes' rows (unwind_function_rows) are its bytes exactly. The rows satisfy unwind_rows_check.
static inline __attribute__((always_inline)) void unwind_rows_impl(UnwindWriter* output, const UnwindFunction* function, uint64_t cie, bool emit, uint32_t* lsda_location)
{
    _Static_assert(BUSTER_EMISSION_X86_DWARF_REGISTERS <= 128, "CFI rule prefixes encode registers in one byte");
    UnwindWriter cursor = {
        .bytes = emit ? output->bytes : 0,
        .size = output->size,
    };
    UnwindWriter* const writer = &cursor;
    const uint64_t fde = writer->size;
    unwind_integer(writer, 0, 4); // patched record length
    unwind_integer(writer, (uint32_t)(fde + 4 - cie), 4);
    unwind_integer(writer, 0, 4); // relocated initial location
    unwind_integer(writer, function->size, 4);
    unwind_integer(writer, function->lsda != 0 ? 4 : 0, 1); // FDE augmentation data length
    if (function->lsda != 0)
    {
        // The LSDA pointer (#4701), relocated by the caller: its field's offset where it asks.
        if (lsda_location != NULL)
        {
            *lsda_location = (uint32_t)writer->size;
        }
        unwind_integer(writer, 0, 4);
    }
    uint32_t previous = 0;
    uint32_t cfa_register = BUSTER_EMISSION_X86_RSP;
    int64_t cfa_offset = 8;
    uint32_t saved_registers[BUSTER_UNWIND_ROW_STATES];
    int64_t saved_offsets[BUSTER_UNWIND_ROW_STATES];
    uint32_t depth = 0;
    // The rows are the writer's input, apart from its output (unwind_write's contract): read once, not after each store.
    const EmissionFrameRow* rows = function->rows;
    const uint32_t row_count = function->row_count;
    for (uint32_t i = 0; i < row_count; i += 1)
    {
        const EmissionFrameRow row = rows[i];
        if (row.kind != EMISSION_FRAME_REMEMBER_STATE && row.offset != previous)
        {
            const uint32_t delta = row.offset - previous;
            if (delta < 64)
            {
                unwind_integer(writer, 0x40 | delta, 1); // DW_CFA_advance_loc
            }
            else if (delta < 256)
            {
                unwind_integer(writer, 2 | (delta << 8), 2); // DW_CFA_advance_loc1
            }
            else if (delta < 65536)
            {
                unwind_integer(writer, 3 | (delta << 8), 3); // DW_CFA_advance_loc2
            }
            else
            {
                const uint64_t instruction = 4 | ((uint64_t)delta << 8); // DW_CFA_advance_loc4
                if (writer->bytes != 0)
                {
                    memcpy(writer->bytes + writer->size, &instruction, 5);
                }
                writer->size += 5;
            }
            previous = row.offset;
        }
        switch (row.kind)
        {
            case EMISSION_FRAME_CFA:
            {
                if (row.reg == cfa_register && row.value != cfa_offset)
                {
                    unwind_row_leb(writer, 0x0e, 1, (uint64_t)row.value, false);
                }
                else if (row.reg != cfa_register && row.value == cfa_offset)
                {
                    unwind_integer(writer, 0x0d | ((uint32_t)row.reg << 8), 2);
                }
                else if (row.reg != cfa_register)
                {
                    unwind_row_leb(writer, 0x0c | ((uint32_t)row.reg << 8), 2, (uint64_t)row.value, false);
                }
                cfa_register = row.reg;
                cfa_offset = row.value;
            } break;
            case EMISSION_FRAME_CFA_OFFSET:
            {
                unwind_row_leb(writer, 0x0e, 1, (uint64_t)row.value, false);
                cfa_offset = row.value;
            } break;
            case EMISSION_FRAME_OFFSET:
            {
                // The CIE's data alignment is -8: a slot at CFA - 8n is n.
                const int64_t factored = -(row.value / 8);
                if (factored >= 0 && row.reg < 64)
                {
                    unwind_row_leb(writer, 0x80 | row.reg, 1, (uint64_t)factored, false);
                }
                else
                {
                    unwind_row_leb(writer, 0x11 | ((uint32_t)row.reg << 8), 2, (uint64_t)factored, true);
                }
            } break;
            case EMISSION_FRAME_REGISTER:
            {
                unwind_integer(writer, 0x09 | ((uint32_t)row.reg << 8) | ((uint32_t)row.value << 16), 3);
            } break;
            case EMISSION_FRAME_RESTORE:
            {
                unwind_integer(writer, 0xc0 | row.reg, 1); // DW_CFA_restore, to the CIE's rule
            } break;
            case EMISSION_FRAME_SAME_VALUE:
            {
                unwind_integer(writer, 0x08 | ((uint32_t)row.reg << 8), 2);
            } break;
            case EMISSION_FRAME_UNDEFINED:
            {
                unwind_integer(writer, 0x07 | ((uint32_t)row.reg << 8), 2);
            } break;
            case EMISSION_FRAME_REMEMBER_STATE:
            {
                unwind_integer(writer, 0x0a, 1);
                saved_registers[depth] = cfa_register;
                saved_offsets[depth] = cfa_offset;
                depth += 1;
            } break;
            case EMISSION_FRAME_RESTORE_STATE:
            {
                unwind_integer(writer, 0x0b, 1);
                depth -= 1;
                cfa_register = saved_registers[depth];
                cfa_offset = saved_offsets[depth];
            } break;
        }
    }
    const uint64_t end = (writer->size + 7) & ~UINT64_C(7);
    if (writer->bytes != 0)
    {
        _mm_mask_storeu_epi8(writer->bytes + writer->size, (__mmask16)_bzhi_u32(0xff, (uint32_t)(end - writer->size)), _mm_setzero_si128());
        const uint32_t length = (uint32_t)(end - fde - 4);
        memcpy(writer->bytes + fde, &length, 4);
    }
    output->size = end;
}

// Specialize the sizing pass so its row loop has no output accesses or byte packing.
static void unwind_rows(UnwindWriter* writer, const UnwindFunction* function, uint64_t cie, uint32_t* lsda_location)
{
    if (writer->bytes != 0)
    {
        unwind_rows_impl(writer, function, cie, true, lsda_location);
    }
    else
    {
        unwind_rows_impl(writer, function, cie, false, NULL);
    }
}

// A row program's FDE's bytes: its writer's, measured.
static uint64_t unwind_rows_bytes(const UnwindFunction* function)
{
    UnwindWriter writer = { 0 };
    unwind_rows(&writer, function, 0, NULL);
    return writer.size;
}

static void unwind_row(EmissionFrameRow* rows, uint32_t* count, uint32_t capacity, uint32_t offset, uint32_t kind, uint32_t reg, int64_t value)
{
    if (*count < capacity)
    {
        rows[*count] = (EmissionFrameRow){ .offset = offset, .value = value, .reg = (uint16_t)reg, .kind = (uint8_t)kind };
    }
    *count += 1;
}

// The rows of a fixed shape's descriptor (UnwindFunction without rows, which unwind_check accepts) in the templates'
// order, which the row writer writes as their bytes: each push's CFA offset and slot, rbp's pointing, the allocation, each
// tail call's remembered state, teardown and restored state, then the epilogue's release, pops and restored registers.
// Writes at most `capacity` of them; returns how many there are.
static uint32_t unwind_function_rows(const UnwindFunction* function, EmissionFrameRow* rows, uint32_t capacity)
{
    uint32_t count = 0;
    uint32_t event = 0;
    const uint32_t pushes = (uint32_t)__builtin_popcount(function->saved);
    const uint32_t per = unwind_tail_events(function);
    int64_t cfa = 8;
    if (function->pointer != 0)
    {
        unwind_row(rows, &count, capacity, function->offsets[event], EMISSION_FRAME_CFA_OFFSET, 0, 16);
        unwind_row(rows, &count, capacity, function->offsets[event], EMISSION_FRAME_OFFSET, unwind_registers[1], -16);
        event += 1;
        unwind_row(rows, &count, capacity, function->offsets[event], EMISSION_FRAME_CFA, unwind_registers[1], 16);
        event += 1;
        int32_t slot = 16;
        for (uint32_t reg = 0; reg < BUSTER_UNWIND_SAVED; reg += 1)
        {
            if ((function->saved & (1u << reg)) != 0)
            {
                slot += 8;
                unwind_row(rows, &count, capacity, function->offsets[event], EMISSION_FRAME_OFFSET, unwind_registers[reg], -slot);
                event += 1;
            }
        }
    }
    for (uint32_t reg = 0; function->pointer == 0 && reg < BUSTER_UNWIND_SAVED; reg += 1)
    {
        if ((function->saved & (1u << reg)) != 0)
        {
            cfa += 8;
            unwind_row(rows, &count, capacity, function->offsets[event], EMISSION_FRAME_CFA_OFFSET, 0, cfa);
            unwind_row(rows, &count, capacity, function->offsets[event], EMISSION_FRAME_OFFSET, unwind_registers[reg], -cfa);
            event += 1;
        }
    }
    if (function->pointer == 0 && function->frame_size != 0)
    {
        unwind_row(rows, &count, capacity, function->offsets[event], EMISSION_FRAME_CFA_OFFSET, 0, cfa + function->frame_size);
        event += 1;
    }
    // The tail calls' and the epilogue's teardowns: the same transitions at their own ends.
    for (uint32_t tail = 0; tail <= function->tail_count; tail += 1)
    {
        const bool epilogue = tail == function->tail_count;
        const uint32_t* ends = epilogue ? function->offsets + event : function->tails + (uint64_t)tail * per;
        if (epilogue && function->open != 0)
        {
            break;
        }
        uint32_t at = 0;
        if (!epilogue)
        {
            const uint32_t before = count != 0 && count <= capacity ? rows[count - 1].offset : 0;
            unwind_row(rows, &count, capacity, before, EMISSION_FRAME_REMEMBER_STATE, 0, 0);
        }
        int32_t teardown = 8 + 8 * (int32_t)pushes;
        if (function->pointer == 0 && function->frame_size != 0)
        {
            unwind_row(rows, &count, capacity, ends[at], EMISSION_FRAME_CFA_OFFSET, 0, teardown);
            at += 1;
        }
        for (uint32_t reg = BUSTER_UNWIND_SAVED; reg > 0; reg -= 1)
        {
            if ((function->saved & (1u << (reg - 1))) != 0)
            {
                if (function->pointer == 0)
                {
                    teardown -= 8;
                    unwind_row(rows, &count, capacity, ends[at], EMISSION_FRAME_CFA_OFFSET, 0, teardown);
                }
                unwind_row(rows, &count, capacity, ends[at], EMISSION_FRAME_RESTORE, unwind_registers[reg - 1], 0);
                at += 1;
            }
        }
        if (function->pointer != 0)
        {
            unwind_row(rows, &count, capacity, ends[at], EMISSION_FRAME_CFA, BUSTER_EMISSION_X86_RSP, 8);
            unwind_row(rows, &count, capacity, ends[at], EMISSION_FRAME_RESTORE, unwind_registers[1], 0);
            at += 1;
        }
        if (!epilogue)
        {
            unwind_row(rows, &count, capacity, ends[at], EMISSION_FRAME_RESTORE_STATE, 0, 0);
        }
    }
    return count;
}

// Rows' canonical form, in place: the rows at the function's end describe no instruction, and a state restored there
// restores nothing, so they go, each restored state's remembering with it (a function whose last return is its last
// record has no state to remember for its epilogue, whose rules no instruction follows). Returns how many rows remain.
// The rows' offsets don't decrease, as resolution leaves them.
static uint32_t unwind_rows_canonical(EmissionFrameRow* rows, uint32_t count, uint32_t size)
{
    uint32_t end = count;
    uint32_t unmatched = 0;
    while (end > 0 && rows[end - 1].offset >= size)
    {
        unmatched += rows[end - 1].kind == EMISSION_FRAME_RESTORE_STATE ? 1 : 0;
        end -= 1;
    }
    // Match restores inside the surviving prefix first. Only a remember with no such restore can be discarded.
    // Its offset is dead, so use it to link the discarded rows in increasing order, with end as the sentinel.
    uint32_t restores = 0;
    uint32_t removed = end;
    for (uint32_t i = end; unmatched != 0 && i > 0; i -= 1)
    {
        const uint8_t kind = rows[i - 1].kind;
        if (kind == EMISSION_FRAME_RESTORE_STATE)
        {
            restores += 1;
        }
        else if (kind == EMISSION_FRAME_REMEMBER_STATE)
        {
            if (restores != 0)
            {
                restores -= 1;
            }
            else
            {
                rows[i - 1].offset = removed;
                removed = i - 1;
                unmatched -= 1;
            }
        }
    }
    // The prefix before the first removal is already in place. Move each intervening run once.
    uint32_t kept = removed;
    while (removed < end)
    {
        const uint32_t next = rows[removed].offset;
        const uint32_t run = next - removed - 1;
        if (run != 0)
        {
            memmove(rows + kept, rows + removed + 1, (size_t)run * sizeof(*rows));
            kept += run;
        }
        removed = next;
    }
    return kept;
}

// A function's descriptor from its rows (unwind_rows_canonical's): its simple fixed shape where the rows are exactly
// one's (pushes, an allocation, its release and pops: unwind_function_rows of the descriptor they spell), which the
// templates take; otherwise a row program over them, which the row writer writes, and whose rows must outlive
// the descriptor. Refuses rows unwind_rows_check refuses.
static UnwindError unwind_rows_function(const EmissionFrameRow* rows, uint32_t count, uint32_t size, UnwindFunction* output)
{
    UnwindFunction program = {
        .size = size,
        .open = BUSTER_UNWIND_ROWS,
        .rows = count != 0 ? rows : 0,
        .row_count = count,
    };
    UnwindError error = unwind_rows_check(&program);
    // The simple shape's candidate: its pushes' registers, the allocation past them and its transitions' offsets.
    UnwindFunction simple = { .size = size };
    bool candidate = error == UNWIND_OK && count != 0;
    uint32_t events = 0;
    for (uint32_t i = 0; candidate && i < count; i += 1)
    {
        const EmissionFrameRow row = rows[i];
        candidate = row.kind == EMISSION_FRAME_CFA_OFFSET || row.kind == EMISSION_FRAME_OFFSET || row.kind == EMISSION_FRAME_RESTORE;
        if (candidate && row.kind == EMISSION_FRAME_OFFSET)
        {
            uint32_t bit = BUSTER_UNWIND_SAVED;
            for (uint32_t r = 0; r < BUSTER_UNWIND_SAVED; r += 1)
            {
                bit = unwind_registers[r] == row.reg ? r : bit;
            }
            candidate = bit < BUSTER_UNWIND_SAVED && (simple.saved & (1u << bit)) == 0;
            simple.saved |= candidate ? (uint8_t)(1u << bit) : 0;
        }
        if (candidate && (i == 0 || row.offset != rows[i - 1].offset))
        {
            candidate = events < BUSTER_UNWIND_EVENTS;
            simple.offsets[candidate ? events : 0] = row.offset;
            events += 1;
        }
    }
    if (candidate)
    {
        // The allocation: the largest CFA offset past the pushes'.
        int64_t largest = 8;
        for (uint32_t i = 0; i < count; i += 1)
        {
            largest = rows[i].kind == EMISSION_FRAME_CFA_OFFSET && rows[i].value > largest ? rows[i].value : largest;
        }
        const int64_t pushed = 8 + 8 * __builtin_popcount(simple.saved);
        // Rows can express more than the fixed imm32 allocation: check before narrowing.
        candidate = largest >= pushed && largest - pushed <= INT32_MAX;
        simple.frame_size = candidate ? (uint32_t)(largest - pushed) : 0;
        simple.event_count = (uint8_t)events;
        candidate = candidate && events == unwind_events(&simple) && unwind_check(&simple, 1) == UNWIND_OK;
    }
    if (candidate)
    {
        EmissionFrameRow canonical[3 * BUSTER_UNWIND_EVENTS];
        const uint32_t expected = unwind_function_rows(&simple, canonical, BUSTER_ARRAY_LENGTH(canonical));
        candidate = expected == count && memcmp(canonical, rows, (uint64_t)count * sizeof(EmissionFrameRow)) == 0;
    }
    if (error == UNWIND_OK)
    {
        *output = candidate ? simple : program;
        if (count == 0)
        {
            // No rows: the CIE's rules throughout, the frameless shape.
            *output = (UnwindFunction){ .size = size };
        }
    }
    return error;
}

// ---------------------------------------------------------------------------------------------------------------------
// Original template construction, once before the batch writers

// The CIE every FDE points back to: its pair's, or the batch's shared one. Six trailing nops align its successor to
// eight bytes.
static const uint8_t unwind_cie[BUSTER_UNWIND_CIE_BYTES] = {
    36, 0, 0, 0, 0, 0, 0, 0, 1, 'z', 'R', 0, 1, 0x78, 16, 1,
    0x1b, 0x0c, 7, 8, 0x90, 1, 0x08, 3, 0x08, 6, 0x08, 12, 0x08, 13, 0x08, 14,
    0x08, 15, 0, 0, 0, 0, 0, 0,
};

// The augmented CIE (#4701): zPLR, a seven-byte augmentation (the personality's indirect pcrel sdata4 encoding
// and its field at BUSTER_UNWIND_AUG_PERSONALITY, the LSDA's and FDE's pcrel sdata4), then the plain CIE's
// initial instructions and nops to eight bytes.
static const uint8_t unwind_aug_cie[BUSTER_UNWIND_AUG_CIE_BYTES] = {
    44, 0, 0, 0, 0, 0, 0, 0, 1, 'z', 'P', 'L', 'R', 0, 1, 0x78,
    16, 7, 0x9b, 0, 0, 0, 0, 0x1b, 0x1b, 0x0c, 7, 8, 0x90, 1, 0x08, 3,
    0x08, 6, 0x08, 12, 0x08, 13, 0x08, 14, 0x08, 15, 0, 0, 0, 0, 0, 0,
};

// Each shape's FDE: its bytes, which hole (a byte of the two vectors unwind_function_vector permutes) fills each byte
// that has one, and a bit per such byte. A frame pointer's shapes follow the others', by its other saves' mask.
// unwind_prologues has each template's bytes through its prologue's last rule and unwind_ends through its epilogue's,
// its last (the writers pad): a function written in parts (unwind_function_parts) takes the two ranges apart.
static BUSTER_BAKED_UNIT uint8_t unwind_templates[BUSTER_UNWIND_SHAPES][BUSTER_UNWIND_TEMPLATE_BYTES] __attribute__((aligned(64)));
static BUSTER_BAKED_UNIT uint8_t unwind_indices[BUSTER_UNWIND_SHAPES][BUSTER_UNWIND_TEMPLATE_BYTES] __attribute__((aligned(64)));
static BUSTER_BAKED_UNIT uint64_t unwind_patches[BUSTER_UNWIND_SHAPES][BUSTER_UNWIND_TEMPLATE_BYTES / 64];
static BUSTER_BAKED_UNIT uint8_t unwind_prologues[BUSTER_UNWIND_SHAPES];
static BUSTER_BAKED_UNIT uint8_t unwind_ends[BUSTER_UNWIND_SHAPES];
// A tail call's CFI (UnwindFunction.tails) by its function's shape (unwind_tail_shape): as many tail calls as 64
// bytes and sixteen events hold, one after another (unwind_tail_groups of them, unwind_tail_segments bytes each before
// compaction), with the holes of their events' deltas and opcodes.
static BUSTER_BAKED_UNIT uint8_t unwind_tail_templates[BUSTER_UNWIND_TAIL_SHAPES][64] __attribute__((aligned(64)));
static BUSTER_BAKED_UNIT uint8_t unwind_tail_indices[BUSTER_UNWIND_TAIL_SHAPES][64] __attribute__((aligned(64)));
static BUSTER_BAKED_UNIT uint64_t unwind_tail_patches[BUSTER_UNWIND_TAIL_SHAPES];
static BUSTER_BAKED_UNIT uint8_t unwind_tail_segments[BUSTER_UNWIND_TAIL_SHAPES];
static BUSTER_BAKED_UNIT uint8_t unwind_tail_groups[BUSTER_UNWIND_TAIL_SHAPES];
static BUSTER_BAKED_UNIT bool unwind_ready;

typedef struct UnwindTemplateBuilder UnwindTemplateBuilder;
struct UnwindTemplateBuilder
{
    uint8_t* bytes;
    uint8_t* indices;
    uint64_t* patches;
    uint32_t capacity;
    // The hole of the first event's opcode; the other events' follow it.
    uint32_t opcodes;
    uint32_t size;
    bool valid;
};

static void unwind_template_byte(UnwindTemplateBuilder* builder, uint8_t value, uint32_t source)
{
    const uint32_t at = builder->size;
    if (at >= builder->capacity)
    {
        builder->valid = false;
    }
    else
    {
        builder->bytes[at] = value;
        if (source < 128)
        {
            builder->indices[at] = (uint8_t)source;
            builder->patches[at / 64] |= 1ull << (at & 63);
        }
    }
    builder->size += 1;
}

// An advance to `event`: its opcode's hole, and its delta's four, which the first input vector keeps even for the
// short forms.
static void unwind_template_advance(UnwindTemplateBuilder* builder, uint32_t event)
{
    unwind_template_byte(builder, 0, builder->opcodes + event);
    for (uint32_t byte = 0; byte < 4; byte += 1)
    {
        unwind_template_byte(builder, 0, 4 * event + byte);
    }
}

// A shape's FDE in its template: the header, the prologue's CFI (`prologue` gets the bytes through it) and the
// epilogue's, in the order of the function's events. Without a frame pointer each push moves the CFA and saves its
// register, an allocation (`width` bytes of CFA ULEB, 0 for none) moves the CFA, and the release and pops move it back.
// With one, rbp's push and its mov from rsp make the CFA rbp's, the other pushes move none, and rbp's pop, the last,
// makes it rsp's again. Returns the events.
static uint32_t unwind_template_shape(UnwindTemplateBuilder* builder, uint32_t saved, uint32_t width, bool pointer, uint32_t* prologue)
{
    // Compact FDE length (the second vector's dword 2), backward CIE pointer (its dword 1), relocated initial
    // PC, range (the first vector's dword 14), and zero augmentation length.
    for (uint32_t byte = 0; byte < 17; byte += 1)
    {
        const uint32_t source = byte < 4 ? 72 + byte : byte < 8 ? 64 + byte : byte >= 12 && byte < 16 ? 56 + byte - 12 : 128;
        unwind_template_byte(builder, 0, source);
    }
    uint32_t cfa = 8;
    uint32_t event = 0;
    if (pointer)
    {
        unwind_template_advance(builder, event);
        event += 1;
        unwind_template_byte(builder, 0x0e, 128); // DW_CFA_def_cfa_offset 16
        unwind_template_byte(builder, 16, 128);
        unwind_template_byte(builder, (uint8_t)(0x80 | unwind_registers[1]), 128); // DW_CFA_offset rbp, the CFA's second slot
        unwind_template_byte(builder, 2, 128);
        unwind_template_advance(builder, event);
        event += 1;
        unwind_template_byte(builder, 0x0d, 128); // DW_CFA_def_cfa_register rbp
        unwind_template_byte(builder, unwind_registers[1], 128);
    }
    uint32_t slot = 2;
    for (uint32_t reg = 0; reg < BUSTER_UNWIND_SAVED; reg += 1)
    {
        if ((saved & (1u << reg)) != 0)
        {
            unwind_template_advance(builder, event);
            event += 1;
            cfa += 8;
            slot += 1;
            if (!pointer)
            {
                unwind_template_byte(builder, 0x0e, 128);
                unwind_template_byte(builder, (uint8_t)cfa, 128);
            }
            unwind_template_byte(builder, (uint8_t)(0x80 | unwind_registers[reg]), 128); // DW_CFA_offset
            unwind_template_byte(builder, (uint8_t)(pointer ? slot : cfa / 8), 128);
        }
    }
    if (width != 0)
    {
        unwind_template_advance(builder, event);
        event += 1;
        unwind_template_byte(builder, 0x0e, 128);
        for (uint32_t byte = 0; byte < width; byte += 1)
        {
            unwind_template_byte(builder, 0, 60 + byte);
        }
    }
    *prologue = builder->size;
    if (width != 0)
    {
        unwind_template_advance(builder, event);
        event += 1;
        unwind_template_byte(builder, 0x0e, 128);
        unwind_template_byte(builder, (uint8_t)cfa, 128);
    }
    for (uint32_t reg = BUSTER_UNWIND_SAVED; reg > 0; reg -= 1)
    {
        if ((saved & (1u << (reg - 1))) != 0)
        {
            unwind_template_advance(builder, event);
            event += 1;
            cfa -= 8;
            if (!pointer)
            {
                unwind_template_byte(builder, 0x0e, 128);
                unwind_template_byte(builder, (uint8_t)cfa, 128);
            }
            unwind_template_byte(builder, (uint8_t)(0xc0 | unwind_registers[reg - 1]), 128); // DW_CFA_restore, to the CIE's same_value
        }
    }
    if (pointer)
    {
        unwind_template_advance(builder, event);
        event += 1;
        unwind_template_byte(builder, 0x0c, 128); // DW_CFA_def_cfa rsp, 8
        unwind_template_byte(builder, 7, 128);
        unwind_template_byte(builder, 8, 128);
        unwind_template_byte(builder, (uint8_t)(0xc0 | unwind_registers[1]), 128);
    }
    return event;
}

// One tail call's CFI in a template, its events from `event`: the body's rules remembered, its teardown's transitions as
// the epilogue's (the release, when there is an allocation, and each pop, which restores its register; with a frame
// pointer the pops and then rbp's, which makes the CFA rsp's), and after its jump the body's rules again. The CFA's
// offsets past the pushes are a byte each. Returns the event after its last.
static uint32_t unwind_template_tail(UnwindTemplateBuilder* builder, uint32_t saved, bool frame, bool pointer, uint32_t event)
{
    unwind_template_byte(builder, 0x0a, 128); // DW_CFA_remember_state
    uint32_t cfa = 8 + 8 * (uint32_t)__builtin_popcount(saved);
    if (frame)
    {
        unwind_template_advance(builder, event);
        event += 1;
        unwind_template_byte(builder, 0x0e, 128);
        unwind_template_byte(builder, (uint8_t)cfa, 128);
    }
    for (uint32_t reg = BUSTER_UNWIND_SAVED; reg > 0; reg -= 1)
    {
        if ((saved & (1u << (reg - 1))) != 0)
        {
            unwind_template_advance(builder, event);
            event += 1;
            cfa -= 8;
            if (!pointer)
            {
                unwind_template_byte(builder, 0x0e, 128);
                unwind_template_byte(builder, (uint8_t)cfa, 128);
            }
            unwind_template_byte(builder, (uint8_t)(0xc0 | unwind_registers[reg - 1]), 128);
        }
    }
    if (pointer)
    {
        unwind_template_advance(builder, event);
        event += 1;
        unwind_template_byte(builder, 0x0c, 128);
        unwind_template_byte(builder, 7, 128);
        unwind_template_byte(builder, 8, 128);
        unwind_template_byte(builder, (uint8_t)(0xc0 | unwind_registers[1]), 128);
    }
    unwind_template_advance(builder, event);
    event += 1;
    unwind_template_byte(builder, 0x0b, 128); // DW_CFA_restore_state
    return event;
}

// A function's tail calls' template: its saves' and whether it allocates, or with a frame pointer its other saves'.
static uint32_t unwind_tail_shape(const UnwindFunction* function)
{
    return function->pointer != 0 ? 128 + function->saved : 2 * (uint32_t)function->saved + (function->frame_size != 0 ? 1 : 0);
}

static bool unwind_initialize(void)
{
    memset(unwind_templates, 0, sizeof(unwind_templates));
    memset(unwind_indices, 0, sizeof(unwind_indices));
    memset(unwind_patches, 0, sizeof(unwind_patches));
    memset(unwind_prologues, 0, sizeof(unwind_prologues));
    memset(unwind_ends, 0, sizeof(unwind_ends));
    memset(unwind_tail_templates, 0, sizeof(unwind_tail_templates));
    memset(unwind_tail_indices, 0, sizeof(unwind_tail_indices));
    memset(unwind_tail_patches, 0, sizeof(unwind_tail_patches));
    memset(unwind_tail_segments, 0, sizeof(unwind_tail_segments));
    memset(unwind_tail_groups, 0, sizeof(unwind_tail_groups));
    bool valid = true;
    for (uint32_t shape = 0; shape < BUSTER_UNWIND_SHAPES; shape += 1)
    {
        // A frame pointer's shape has no RBP among its other saves: those masks' templates stay empty.
        const bool pointer = shape >= BUSTER_UNWIND_SHAPE_POINTERS;
        const uint32_t saved = pointer ? shape - BUSTER_UNWIND_SHAPE_POINTERS : shape / BUSTER_UNWIND_SHAPE_WIDTHS;
        const uint32_t width = pointer ? 0 : shape % BUSTER_UNWIND_SHAPE_WIDTHS;
        if (!pointer || (saved & 2) == 0)
        {
            // The second input vector's bytes 12..25 hold the opcodes. Its first three dwords hold the final CFA byte,
            // CIE pointer and compact FDE length.
            UnwindTemplateBuilder builder = {
                .bytes = unwind_templates[shape],
                .indices = unwind_indices[shape],
                .patches = unwind_patches[shape],
                .capacity = BUSTER_UNWIND_TEMPLATE_BYTES,
                .opcodes = 76,
                .valid = true,
            };
            uint32_t prologue = 0;
            const uint32_t events = unwind_template_shape(&builder, saved, width, pointer, &prologue);
            unwind_prologues[shape] = (uint8_t)prologue;
            unwind_ends[shape] = (uint8_t)builder.size;
            valid = valid && builder.valid && events <= BUSTER_UNWIND_EVENTS;
        }
    }
    for (uint32_t shape = 0; shape < BUSTER_UNWIND_TAIL_SHAPES; shape += 1)
    {
        const bool pointer = shape >= 128;
        const uint32_t saved = pointer ? shape - 128 : shape / 2;
        const bool frame = !pointer && (shape & 1) != 0;
        if (!pointer || (saved & 2) == 0)
        {
            // The deltas are the first input vector's sixteen dwords and the opcodes the second's first sixteen bytes.
            UnwindTemplateBuilder builder = {
                .bytes = unwind_tail_templates[shape],
                .indices = unwind_tail_indices[shape],
                .patches = &unwind_tail_patches[shape],
                .capacity = 64,
                .opcodes = 64,
                .valid = true,
            };
            const uint32_t pushes = (uint32_t)__builtin_popcount(saved);
            const uint32_t per = pushes + (pointer || frame ? 1 : 0) + 1;
            const uint32_t segment = 1 + (frame ? 7 : 0) + pushes * (pointer ? 6 : 8) + (pointer ? 9 : 0) + 6;
            const uint32_t group = 16 / per < 64 / segment ? 16 / per : 64 / segment;
            uint32_t event = 0;
            for (uint32_t tail = 0; tail < group; tail += 1)
            {
                event = unwind_template_tail(&builder, saved, frame, pointer, event);
            }
            unwind_tail_segments[shape] = (uint8_t)segment;
            unwind_tail_groups[shape] = (uint8_t)group;
            valid = valid && builder.valid && group != 0 && builder.size == group * segment && event == group * per;
        }
    }
    unwind_ready = valid;
    return valid;
}

// ---------------------------------------------------------------------------------------------------------------------
// Eight-descriptor classification and bounded byte-template expansion

typedef struct UnwindBatch UnwindBatch;
struct UnwindBatch
{
    uint32_t shapes[BUSTER_UNWIND_BATCH];
    // Each FDE's bytes, and all of them.
    uint32_t sizes[BUSTER_UNWIND_BATCH];
    uint64_t lebs[BUSTER_UNWIND_BATCH];
    uint64_t bytes;
    bool limited;
};

// A function's fourteen offsets as deltas, each from the one before it, in the low fourteen dwords. The load is the
// 64 bytes from the offsets, inside the descriptor: its last two dwords are the descriptor's next fields, which no
// consumer reads as deltas (the size pass masks the inactive events out; emission puts the range and the CFA's bytes
// there). No mask of constants is formed: a 16-bit immediate's move into a register keeps the register's old value as an
// input, which chained the batch's lanes one after another (#3454).
static __m512i unwind_deltas(const UnwindFunction* function)
{
    _Static_assert(offsetof(UnwindFunction, offsets) + 64 <= sizeof(UnwindFunction), "the offsets' 64-byte load stays in the descriptor");
    const __m512i offsets = _mm512_loadu_si512(function->offsets);
    return _mm512_sub_epi32(offsets, _mm512_alignr_epi32(offsets, _mm512_setzero_si512(), 15));
}

// A function's deltas when its tail calls (UnwindFunction.tails) interrupt its offsets between its prologue and its
// epilogue: the epilogue's first delta is from the last tail's jump, not from the prologue.
static __m512i unwind_deltas_parts(const UnwindFunction* function)
{
    __m512i deltas = unwind_deltas(function);
    const uint32_t prologue = unwind_prologue_events(function);
    if (function->tail_count != 0 && function->event_count > prologue)
    {
        const uint64_t tail_events = (uint64_t)function->tail_count * unwind_tail_events(function);
        deltas = _mm512_mask_set1_epi32(deltas, (__mmask16)(1u << prologue), (int32_t)(function->offsets[prologue] - function->tails[tail_events - 1]));
    }
    return deltas;
}

// Bytes removed from loc4 advances of `deltas` (the `events` of them): 4, 3, 2 or 0 per event. Threshold masks
// classify all events at once.
static inline __attribute__((always_inline)) uint32_t unwind_reduction(__m512i deltas, __mmask16 events)
{
    const __mmask16 primary = events & _mm512_cmplt_epu32_mask(deltas, _mm512_set1_epi32(64));
    const __mmask16 byte = events & _mm512_cmplt_epu32_mask(deltas, _mm512_set1_epi32(256));
    const __mmask16 word = events & _mm512_cmplt_epu32_mask(deltas, _mm512_set1_epi32(65536));
    return (uint32_t)__builtin_popcount(primary) + (uint32_t)__builtin_popcount(byte) + 2 * (uint32_t)__builtin_popcount(word);
}

// Bytes removed from a fixed shape's loc4 template.
static uint32_t unwind_advance_reduction(const UnwindFunction* function)
{
    return unwind_reduction(unwind_deltas(function), (__mmask16)_bzhi_u32(0xffff, function->event_count));
}

// Sixteen of a function's tail calls' events (the `events` of them that there are) as deltas: each from the event
// before it, the first from `previous`.
static inline __attribute__((always_inline)) __m512i unwind_tail_deltas(const uint32_t* tails, __mmask16 events, uint32_t previous)
{
    const __m512i ends = _mm512_maskz_loadu_epi32(events, tails);
    return _mm512_sub_epi32(ends, _mm512_alignr_epi32(ends, _mm512_set1_epi32((int32_t)previous), 15));
}

// The FDE's bytes of a function written in parts (unwind_function_parts), `shape`'s: its template's through its
// prologue, or its epilogue when it has one, and a segment per tail call, less what its advances' smallest forms leave
// out, rounded to eight bytes. The tail calls' events are one column, sixteen deltas a step.
static uint64_t unwind_parts_bytes(const UnwindFunction* function, uint32_t shape)
{
    const uint32_t prologue = unwind_prologue_events(function);
    const uint64_t tail_events = (uint64_t)function->tail_count * unwind_tail_events(function);
    const uint32_t* const tails = function->tails;
    uint64_t bytes = function->open != 0 ? unwind_prologues[shape] : unwind_ends[shape];
    bytes += (uint64_t)function->tail_count * unwind_tail_segments[unwind_tail_shape(function)];
    bytes -= unwind_reduction(unwind_deltas_parts(function), (__mmask16)_bzhi_u32(0xffff, function->event_count));
    uint32_t previous = prologue != 0 ? function->offsets[prologue - 1] : 0;
    for (uint64_t at = 0; at < tail_events; at += 16)
    {
        const uint64_t remaining = tail_events - at;
        const uint32_t step = remaining < 16 ? (uint32_t)remaining : 16;
        const __mmask16 events = (__mmask16)_bzhi_u32(0xffff, step);
        bytes -= unwind_reduction(unwind_tail_deltas(tails + at, events, previous), events);
        previous = tails[at + step - 1];
    }
    return (bytes + 7) & ~UINT64_C(7);
}

// The batch's shapes, CFA operands and sizes. An emission pass's batch (`emitting`) leaves its row programs and parts
// lanes unsized: their writers size them as they write them (#4334), so a call of more than eight functions sizes each
// once, in the capacity pass.
static UnwindBatch unwind_batch(const UnwindFunction* functions, uint32_t count, bool emitting)
{
    const __m512i zero = _mm512_setzero_si512();
    const __mmask8 lanes = (__mmask8)((1u << count) - 1);
    const uint32_t stride = sizeof(UnwindFunction);
    const __m256i positions = _mm256_setr_epi32(0, stride, 2 * stride, 3 * stride, 4 * stride, 5 * stride, 6 * stride, 7 * stride);
    const __m512i heads = _mm512_mask_i32gather_epi64(zero, lanes, positions, functions, 1);
    // Each function's saved, event_count, pointer and open bytes, and its tail_count above them.
    _Static_assert(offsetof(UnwindFunction, tail_count) == offsetof(UnwindFunction, saved) + 4, "the metadata's 8 bytes");
    const __m256i metadata_positions = _mm256_add_epi32(positions, _mm256_set1_epi32(offsetof(UnwindFunction, saved)));
    const __m512i metadata = _mm512_mask_i32gather_epi64(zero, lanes, metadata_positions, functions, 1);
    const __m512i saved = _mm512_and_si512(metadata, _mm512_set1_epi64(63));
    const __m512i pushes = _mm512_popcnt_epi64(saved);
    const __m512i frame = _mm512_srli_epi64(heads, 32);
    const __m512i range = _mm512_and_si512(heads, _mm512_set1_epi64(UINT32_MAX));
    const __m512i cfa = _mm512_add_epi64(frame, _mm512_add_epi64(_mm512_set1_epi64(8), _mm512_slli_epi64(pushes, 3)));
    __m512i width = _mm512_set1_epi64(1);
    for (uint32_t bits = 7; bits <= 28; bits += 7)
    {
        width = _mm512_mask_add_epi64(width, _mm512_cmpgt_epu64_mask(cfa, _mm512_set1_epi64((1ull << bits) - 1)), width, _mm512_set1_epi64(1));
    }
    width = _mm512_maskz_mov_epi64(_mm512_cmpneq_epi64_mask(frame, zero), width);
    const __m512i shapes = _mm512_add_epi64(_mm512_mullo_epi64(saved, _mm512_set1_epi64(BUSTER_UNWIND_SHAPE_WIDTHS)), width);
    // A frame pointer's template is its own; it, tail calls (#147) and an open frame (#177) make an FDE written in
    // parts, and a row program's is its writer's.
    const __m512i flags = _mm512_and_si512(_mm512_srli_epi64(metadata, 16), _mm512_set1_epi64(0xff));
    const __m512i open = _mm512_and_si512(_mm512_srli_epi64(metadata, 24), _mm512_set1_epi64(0xff));
    const __mmask8 rowed = _mm512_mask_cmpeq_epi64_mask(lanes, open, _mm512_set1_epi64(BUSTER_UNWIND_ROWS));
    const __mmask8 tails = _mm512_mask_cmpneq_epi64_mask(lanes, _mm512_srli_epi64(metadata, 32), zero) | _mm512_mask_cmpneq_epi64_mask(lanes, open, zero);
    const __mmask8 pointers = _mm512_mask_cmpneq_epi64_mask(lanes, flags, zero);
    const __mmask8 parts = pointers | tails;
    const __m512i pointer_shapes = _mm512_add_epi64(saved, _mm512_set1_epi64(BUSTER_UNWIND_SHAPE_POINTERS));
    __m256i shape_indices = _mm512_cvtepi64_epi32(_mm512_mask_mov_epi64(shapes, pointers, pointer_shapes));
    shape_indices = _mm256_mask_or_epi32(shape_indices, parts, shape_indices, _mm256_set1_epi32(BUSTER_UNWIND_SHAPE_PARTS));
    shape_indices = _mm256_mask_mov_epi32(shape_indices, rowed, _mm256_set1_epi32(BUSTER_UNWIND_SHAPE_ROWS));
    // The loc4 template's unaligned size: compact before rounding, otherwise original padding can waste eight bytes.
    __m512i sizes = _mm512_add_epi64(_mm512_set1_epi64(17), _mm512_mullo_epi64(pushes, _mm512_set1_epi64(17)));
    sizes = _mm512_mask_add_epi64(sizes, _mm512_cmpneq_epi64_mask(width, zero), sizes, _mm512_add_epi64(width, _mm512_set1_epi64(13)));
    const __m512i byte_positions = _mm512_set1_epi64(0x0706050403020100ull);
    const __m512i widths = _mm512_mullo_epi64(width, _mm512_set1_epi64(0x0101010101010101ull));
    const __mmask64 continuation = _mm512_cmplt_epu8_mask(_mm512_add_epi8(byte_positions, _mm512_set1_epi8(1)), widths);
    __m512i groups = _mm512_and_si512(_mm512_multishift_epi64_epi8(_mm512_set1_epi64(0x312a231c150e0700ull), cfa), _mm512_set1_epi8(0x7f));
    groups = _mm512_or_si512(groups, _mm512_maskz_set1_epi8(continuation, (char)0x80));
    UnwindBatch batch;
    _mm256_storeu_si256((__m256i*)batch.shapes, shape_indices);
    _mm256_storeu_si256((__m256i*)batch.sizes, _mm512_cvtepi64_epi32(sizes));
    _mm512_storeu_si512(batch.lebs, groups);
    bool limited = ((_mm512_cmpgt_epu64_mask(range, _mm512_set1_epi64(INT32_MAX)) | _mm512_cmpgt_epu64_mask(frame, _mm512_set1_epi64(INT32_MAX))) & lanes) != 0;
    uint64_t total = 0;
    // Fixed descriptors have contiguous event columns, so each lane classifies fourteen deltas together; a lane in
    // parts counts its tail calls' column too, and a row program's bytes are its writer's.
    for (uint32_t lane = 0; lane < count; lane += 1)
    {
        const uint32_t shape = batch.shapes[lane];
        // BUSTER_UNWIND_SHAPE_ROWS has the parts bit too.
        if (!emitting || (shape & BUSTER_UNWIND_SHAPE_PARTS) == 0)
        {
            const uint64_t bytes = shape == BUSTER_UNWIND_SHAPE_ROWS ? unwind_rows_bytes(functions + lane) :
                                   (shape & BUSTER_UNWIND_SHAPE_PARTS) != 0 ? unwind_parts_bytes(functions + lane, shape ^ BUSTER_UNWIND_SHAPE_PARTS) :
                                   (batch.sizes[lane] - unwind_advance_reduction(functions + lane) + 7) & ~UINT32_C(7);
            batch.sizes[lane] = bytes <= UINT32_MAX ? (uint32_t)bytes : 0;
            limited |= bytes > UINT32_MAX;
            total += bytes;
        }
    }
    batch.bytes = total;
    batch.limited = limited;
    return batch;
}

// The smallest advance's form for each delta: its opcode (DW_CFA_advance_loc with the delta, or DW_CFA_advance_loc1,
// loc2 or loc4), and in `operands` which of the delta's four bytes are its operand's.
static inline __attribute__((always_inline)) __m512i unwind_advances(__m512i deltas, __m512i* operands)
{
    const __mmask16 primary = _mm512_cmplt_epu32_mask(deltas, _mm512_set1_epi32(64));
    const __mmask16 byte = _mm512_cmplt_epu32_mask(deltas, _mm512_set1_epi32(256));
    const __mmask16 word = _mm512_cmplt_epu32_mask(deltas, _mm512_set1_epi32(65536));
    __m512i opcodes = _mm512_mask_set1_epi32(_mm512_set1_epi32(4), word, 3);
    opcodes = _mm512_mask_set1_epi32(opcodes, byte, 2);
    opcodes = _mm512_mask_mov_epi32(opcodes, primary, _mm512_or_si512(deltas, _mm512_set1_epi32(0x40)));
    __m512i kept = _mm512_mask_set1_epi32(_mm512_set1_epi32(-1), word, 0xffff);
    kept = _mm512_mask_set1_epi32(kept, byte, 0xff);
    *operands = _mm512_mask_set1_epi32(kept, primary, 0);
    return opcodes;
}

// The two vectors a template's holes name and the bytes its advances keep.
typedef struct UnwindHoles UnwindHoles;
struct UnwindHoles
{
    __m512i low;
    __m512i high;
    __m512i operands;
};

// An FDE's holes from its events' deltas: the first vector's dwords are the deltas, the range and the CFA ULEB's first
// four bytes; the second's the ULEB's fifth byte, the CIE pointer (`cie_pointer` bytes back from its field) and the
// length, then the advances' opcodes from byte 12. The scalars come in by one permutation and one OR, not by masks of
// constants (unwind_deltas says why).
static inline __attribute__((always_inline)) UnwindHoles unwind_fde_holes(const UnwindFunction* function, __m512i deltas, uint64_t leb, uint32_t cie_pointer, uint32_t size)
{
    UnwindHoles holes;
    const __m512i opcodes = unwind_advances(deltas, &holes.operands);
    // Range and CFA bytes are always retained.
    holes.operands = _mm512_or_si512(holes.operands, _mm512_setr_epi32(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, -1));
    const __m128i scalars = _mm_set_epi64x((int64_t)(size - 4), (int64_t)((leb >> 32) | ((uint64_t)cie_pointer << 32)));
    const __m512i last = _mm512_castsi128_si512(_mm_cvtsi64_si128((int64_t)((uint64_t)function->size | (leb << 32))));
    holes.low = _mm512_permutex2var_epi32(deltas, _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 16, 17), last);
    holes.high = _mm512_or_si512(_mm512_zextsi128_si512(scalars), _mm512_maskz_expand_epi8(UINT64_C(0x3fff) << 12, _mm512_castsi128_si512(_mm512_cvtepi32_epi8(opcodes))));
    return holes;
}

// A template's bytes from `start` to `end`, their holes filled and their advances' unused operand bytes dropped, at
// `output`: the input slots retain four bytes per delta, and a parallel keep mask removes the others after expansion.
// The template's tables are 64 bytes aligned. Returns the bytes stored.
static inline __attribute__((always_inline)) uint32_t unwind_expand(uint8_t* output, const uint8_t* bytes, const uint8_t* indices, const uint64_t* patches, uint32_t start,
                                                                    uint32_t end, UnwindHoles holes)
{
    const __m512i zero = _mm512_setzero_si512();
    const __m512i ones = _mm512_set1_epi32(-1);
    uint32_t written = 0;
    for (uint32_t at = start & ~UINT32_C(63); at < end; at += 64)
    {
        const __m512i fixed = _mm512_load_si512(bytes + at);
        const __m512i slots = _mm512_load_si512(indices + at);
        const __m512i values = _mm512_permutex2var_epi8(holes.low, slots, holes.high);
        const __mmask64 patched = patches[at / 64];
        const __m512i complete = _mm512_mask_mov_epi8(fixed, patched, values);
        const __m512i keep_values = _mm512_permutex2var_epi8(holes.operands, slots, ones);
        const __mmask64 lanes = _bzhi_u64(UINT64_MAX, end - at) & ~_bzhi_u64(UINT64_MAX, start > at ? start - at : 0);
        const __mmask64 keep = lanes & (~patched | _mm512_cmpneq_epi8_mask(keep_values, zero));
        _mm512_mask_storeu_epi8(output + written, _bzhi_u64(UINT64_MAX, (uint32_t)__builtin_popcountll(keep)), _mm512_maskz_compress_epi8(keep, complete));
        written += (uint32_t)__builtin_popcountll(keep);
    }
    return written;
}

// A function's FDE from its shape's loc4 template, compacted to `size`, with its CIE `cie_pointer` bytes back from its
// CIE pointer's field. Its padding is whatever the compacted bytes leave to `size`.
static void unwind_function_vector(uint8_t* output, const UnwindFunction* function, uint32_t shape, uint64_t leb, uint32_t cie_pointer, uint32_t size)
{
    const UnwindHoles holes = unwind_fde_holes(function, unwind_deltas(function), leb, cie_pointer, size);
    const uint32_t written = unwind_expand(output, unwind_templates[shape], unwind_indices[shape], unwind_patches[shape], 0, unwind_ends[shape], holes);
    _mm_mask_storeu_epi8(output + written, (__mmask16)_bzhi_u32(0xff, size - written), _mm_setzero_si128());
}

// A function's tail calls' CFI (UnwindFunction.tails) at `output`, between its prologue's and its epilogue's: its
// shape's template holds as many tail calls as sixteen events and 64 bytes do, so each step fills that many tail calls'
// deltas and opcodes, drops the short advances' operand bytes and stores them. `previous` is the offset before the
// first's first event. Returns the bytes stored.
static uint64_t unwind_tails_vector(uint8_t* output, const UnwindFunction* function, uint32_t previous)
{
    const uint32_t shape = unwind_tail_shape(function);
    const uint32_t per = unwind_tail_events(function);
    const uint32_t group = unwind_tail_groups[shape];
    const uint32_t segment = unwind_tail_segments[shape];
    const uint32_t tail_count = function->tail_count;
    const uint32_t* const tails = function->tails;
    const __m512i zero = _mm512_setzero_si512();
    const __m512i ones = _mm512_set1_epi32(-1);
    const __m512i fixed = _mm512_load_si512(unwind_tail_templates[shape]);
    const __m512i slots = _mm512_load_si512(unwind_tail_indices[shape]);
    const __mmask64 patched = unwind_tail_patches[shape];
    uint64_t written = 0;
    for (uint32_t tail = 0; tail < tail_count; tail += group)
    {
        const uint32_t remaining = tail_count - tail;
        const uint32_t step = remaining < group ? remaining : group;
        const uint32_t* const ends = tails + (uint64_t)tail * per;
        __m512i operands;
        const __m512i deltas = unwind_tail_deltas(ends, (__mmask16)_bzhi_u32(0xffff, step * per), previous);
        const __m512i opcodes = _mm512_zextsi128_si512(_mm512_cvtepi32_epi8(unwind_advances(deltas, &operands)));
        const __m512i complete = _mm512_mask_mov_epi8(fixed, patched, _mm512_permutex2var_epi8(deltas, slots, opcodes));
        const __m512i keep_values = _mm512_permutex2var_epi8(operands, slots, ones);
        const __mmask64 keep = _bzhi_u64(UINT64_MAX, step * segment) & (~patched | _mm512_cmpneq_epi8_mask(keep_values, zero));
        _mm512_mask_storeu_epi8(output + written, _bzhi_u64(UINT64_MAX, (uint32_t)__builtin_popcountll(keep)), _mm512_maskz_compress_epi8(keep, complete));
        written += (uint32_t)__builtin_popcountll(keep);
        previous = ends[step * per - 1];
    }
    return written;
}

// A function's FDE in parts, where its shape's template alone isn't it: the template's bytes through the prologue (a
// frame pointer's shapes have their own templates), its tail calls' CFI, and the template's epilogue unless the function
// is open, each compacted after the one before; then the padding to eight bytes and the length, stored last so that
// emission doesn't size the FDE again (unwind_parts_bytes did in the capacity pass, #4334). Returns its bytes.
static uint32_t unwind_function_parts(uint8_t* output, const UnwindFunction* function, uint32_t shape, uint64_t leb, uint32_t cie_pointer)
{
    uint64_t written = 0;
    if (shape == 0)
    {
        // A frameless function's template is its header alone, with no advances to compact: its CIE pointer and range
        // and zeros (the length comes last, the initial location is relocated). Its tail calls follow from its entry.
        _Static_assert(BUSTER_UNWIND_FDE_LOCATION == 8, "the initial location's dword");
        _mm256_mask_storeu_epi8(output, (__mmask32)0x1ffff, _mm256_setr_epi32(0, (int32_t)cie_pointer, 0, (int32_t)function->size, 0, 0, 0, 0));
        written = 17;
        written += function->tail_count != 0 ? unwind_tails_vector(output + written, function, 0) : 0;
    }
    else
    {
        const UnwindHoles holes = unwind_fde_holes(function, unwind_deltas_parts(function), leb, cie_pointer, 0);
        const uint32_t prologue = unwind_prologue_events(function);
        written = unwind_expand(output, unwind_templates[shape], unwind_indices[shape], unwind_patches[shape], 0, unwind_prologues[shape], holes);
        if (function->tail_count != 0)
        {
            written += unwind_tails_vector(output + written, function, prologue != 0 ? function->offsets[prologue - 1] : 0);
        }
        if (function->open == 0)
        {
            written += unwind_expand(output + written, unwind_templates[shape], unwind_indices[shape], unwind_patches[shape], unwind_prologues[shape], unwind_ends[shape], holes);
        }
    }
    const uint32_t size = (uint32_t)((written + 7) & ~UINT64_C(7));
    const uint32_t length = size - 4;
    _mm_mask_storeu_epi8(output + written, (__mmask16)_bzhi_u32(0xff, size - (uint32_t)written), _mm_setzero_si128());
    memcpy(output, &length, sizeof(length));
    return size;
}

// Descriptors satisfy unwind_check, and tables are initialized. Only limits and output capacities are checked here;
// the producer's per-event proof is not repeated. A size query is a normal CAPACITY result when storage is absent.
static UnwindError unwind_write(const UnwindFunction* functions, uint32_t count, UnwindOutput* output)
{
    UnwindError result = output == 0 || (count != 0 && functions == 0) || !unwind_ready ? UNWIND_ERROR_INVALID : UNWIND_OK;
    if (result == UNWIND_OK && count > UINT32_MAX / BUSTER_UNWIND_PAIR_MIN)
    {
        result = UNWIND_ERROR_LIMIT;
    }
    // The CIEs: the shared one, or one before each FDE. An augmented batch (#4701) is shared, its CIE the
    // personality's, and an LSDA function's batch is augmented or its FDE's pointer has no CIE to read it by.
    const bool shared = output != 0 && output->shared;
    const bool augmented = output != 0 && output->augmented;
    const uint64_t cie_bytes = augmented ? BUSTER_UNWIND_AUG_CIE_BYTES : BUSTER_UNWIND_CIE_BYTES;
    result = result == UNWIND_OK && augmented && !shared ? UNWIND_ERROR_INVALID : result;
    for (uint32_t i = 0; result == UNWIND_OK && i < count; i += 1)
    {
        result = functions[i].lsda != 0 && !augmented ? UNWIND_ERROR_INVALID : result;
    }
    if (output != NULL)
    {
        output->personality_location = augmented && shared && count != 0 ? BUSTER_UNWIND_AUG_PERSONALITY : 0;
    }
    uint64_t required = shared ? (count != 0 ? cie_bytes : 0) : (uint64_t)count * cie_bytes;
    // The size pass's batch is the emission's when the call is a single one.
    UnwindBatch batch;
    for (uint32_t first = 0; result == UNWIND_OK && first < count;)
    {
        const uint32_t remaining = count - first;
        const uint32_t lanes = remaining < BUSTER_UNWIND_BATCH ? remaining : BUSTER_UNWIND_BATCH;
        batch = unwind_batch(functions + first, lanes, false);
        required += batch.bytes;
        result = batch.limited ? UNWIND_ERROR_LIMIT : UNWIND_OK;
        result = required > UINT32_MAX ? UNWIND_ERROR_LIMIT : result;
        first += lanes;
    }
    if (result == UNWIND_OK)
    {
        output->size = required;
        if (required > output->capacity || count > output->location_capacity ||
            (required != 0 && output->bytes == 0) || (count != 0 && output->locations == 0))
        {
            result = UNWIND_ERROR_CAPACITY;
        }
    }
    if (result == UNWIND_OK)
    {
        UnwindWriter writer = {
            .bytes = output->bytes,
        };
        uint64_t cie = 0;
        if (shared && count != 0)
        {
            memcpy(writer.bytes, augmented ? unwind_aug_cie : unwind_cie, (size_t)cie_bytes);
            writer.size = cie_bytes;
        }
        for (uint32_t first = 0; first < count;)
        {
            const uint32_t remaining = count - first;
            const uint32_t lanes = remaining < BUSTER_UNWIND_BATCH ? remaining : BUSTER_UNWIND_BATCH;
            if (count > BUSTER_UNWIND_BATCH)
            {
                batch = unwind_batch(functions + first, lanes, true);
            }
            for (uint32_t lane = 0; lane < lanes; lane += 1)
            {
                cie = shared ? 0 : writer.size;
                if (!shared)
                {
                    memcpy(writer.bytes + writer.size, unwind_cie, BUSTER_UNWIND_CIE_BYTES);
                    writer.size += BUSTER_UNWIND_CIE_BYTES;
                }
                output->locations[first + lane] = (uint32_t)(writer.size + BUSTER_UNWIND_FDE_LOCATION);
                const uint32_t shape = batch.shapes[lane];
                const uint32_t cie_pointer = (uint32_t)(writer.size + 4 - cie);
                if (shape == BUSTER_UNWIND_SHAPE_ROWS)
                {
                    unwind_rows(&writer, &functions[first + lane], cie,
                                output->lsda_locations != NULL && first + lane < output->lsda_capacity ? &output->lsda_locations[first + lane] : NULL);
                }
                else if ((shape & BUSTER_UNWIND_SHAPE_PARTS) != 0)
                {
                    writer.size += unwind_function_parts(writer.bytes + writer.size, &functions[first + lane], shape ^ BUSTER_UNWIND_SHAPE_PARTS, batch.lebs[lane], cie_pointer);
                }
                else
                {
                    unwind_function_vector(writer.bytes + writer.size, &functions[first + lane], shape, batch.lebs[lane], cie_pointer, batch.sizes[lane]);
                    writer.size += batch.sizes[lane];
                }
            }
            first += lanes;
        }
    }
    return result;
}
