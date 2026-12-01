// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Tier 1's machine-interval allocator. Include after lane.c. The selector supplies effective uses after folding;
// its liveness adapter supplies half-open ranges in loop-contiguous machine order. This is not a second IR.
// tier1_allocate builds position events, colors unrestricted classes by LIFO reuse in event order (each start takes
// the register of the most recent end at its pressure level), and defers constrained or overfull classes to
// tier1_allocate_scan. tier1_allocate_scan_reference retains the independent scan for tests.
// tier1_allocation_verify independently checks fragments, interference and fixed ranges. tier1_resolve_moves orders
// edge/phi assignments, breaking cycles with a caller-reserved location. No function emits spill machine code.
//
// Columns are borrowed, unpadded, immutable, and may be unaligned. Output and temporary memory belong to one arena;
// inputs and result must not alias its unused capacity. Failure restores its length and leaves the result unchanged.
// Without register-required uses there are at most two fragments per interval. With required uses a spilled value
// reenters a register at its next required use and may be evicted again. Separate input intervals of the same value
// represent holes or machine-constraint splits; their transitions are the producer's.

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "host_isa.h"

#define BUSTER_TIER1_ALLOCATE_MAX_INPUTS (1u << 20)
#define BUSTER_TIER1_ALLOCATE_MAX_POSITIONS (1u << 24)
#define BUSTER_TIER1_ALLOCATE_MAX_USES (1u << 24)
#define BUSTER_TIER1_ALLOCATE_USE_EVENT 0x80000000u
// A CFG value can have many disjoint live intervals (#2995), independently of the input rows above. Each
// interval has two events and at most two fragments; a required use can add two fragments. The independent
// certificate also gives each fragment and fixed range two events, whose links must fit uint32_t. This is the
// tighter bound than the allocator's tagged interval ids (bits 1..30; bit 0 opens/closes and bit 31 marks a use).
// Arena capacity still bounds the storage actually available.
#define BUSTER_TIER1_ALLOCATE_MAX_INTERVALS ((UINT32_MAX - 4u * BUSTER_TIER1_ALLOCATE_MAX_USES - 2u * BUSTER_TIER1_ALLOCATE_MAX_INPUTS) / 6u)
_Static_assert(BUSTER_TIER1_ALLOCATE_MAX_INTERVALS <= (BUSTER_TIER1_ALLOCATE_USE_EVENT >> 1), "interval ids fit below the use-event tag");
_Static_assert(2ull * BUSTER_TIER1_ALLOCATE_MAX_INTERVALS + 2ull * BUSTER_TIER1_ALLOCATE_MAX_USES <= INT32_MAX, "fragment counts fit signed indices");
_Static_assert(2ull * BUSTER_TIER1_ALLOCATE_MAX_INTERVALS + BUSTER_TIER1_ALLOCATE_MAX_USES + BUSTER_TIER1_ALLOCATE_MAX_INPUTS <= UINT32_MAX, "event counts fit their columns");
_Static_assert(6ull * BUSTER_TIER1_ALLOCATE_MAX_INTERVALS + 4ull * BUSTER_TIER1_ALLOCATE_MAX_USES + 2ull * BUSTER_TIER1_ALLOCATE_MAX_INPUTS <= UINT32_MAX, "certificate events fit their links");
_Static_assert(BUSTER_TIER1_ALLOCATE_MAX_USES + BUSTER_TIER1_ALLOCATE_MAX_INPUTS < BUSTER_TIER1_ALLOCATE_USE_EVENT, "use and clobber ids fit below their tag");
// The register classes: general registers (bits 0 to 15), vector registers (0 to 31) and AVX-512's opmask registers
// (#179: k0 to k7, bits 0 to 7). A class's registers are its own; nothing moves a value between classes.
#define BUSTER_TIER1_ALLOCATE_CLASSES 3
#define BUSTER_TIER1_ALLOCATE_GPR 0
#define BUSTER_TIER1_ALLOCATE_VECTOR 1
#define BUSTER_TIER1_ALLOCATE_MASK 2
// The opmask class's value registers, k1 to k7. k0 can't be a write mask (an EVEX instruction's mask field of 0 means
// no mask), so no mask value is ever allocated there: it is the class's scratch register (tier1_cfg.c's), and validation
// refuses a class, an interval or a hint that would put a value in it. A fixed range may name all eight registers
// (BUSTER_TIER1_ALLOCATE_MASK_FILE): a call clobbers k0 too.
#define BUSTER_TIER1_ALLOCATE_MASK_REGISTERS 0xfeu
#define BUSTER_TIER1_ALLOCATE_MASK_FILE 0xffu
#define BUSTER_TIER1_ALLOCATE_REGISTER 0
#define BUSTER_TIER1_ALLOCATE_SPILL 1
#define BUSTER_TIER1_ALLOCATE_REMATERIALIZE 2
#define BUSTER_TIER1_ALLOCATE_REQUIRED 1
#define BUSTER_TIER1_ALLOCATE_NO_REGISTER UINT8_MAX
// A hinted value's last place, where the scan with required uses left it in memory: no register to follow.
#define BUSTER_TIER1_ALLOCATE_MEMORY_HINT 0xfeu
// In a hint_intervals entry: the named interval's register at its end, rather than at its start (#2553).
#define BUSTER_TIER1_ALLOCATE_HINT_EXIT 0x80000000u
// A closing's byte in `last` while its interval, evicted by a clobber, is out of its register (#2735): noted as no hint at
// its end, not as BUSTER_TIER1_ALLOCATE_MEMORY_HINT. Never a register or a hint a reader takes.
#define BUSTER_TIER1_ALLOCATE_CLOBBERED 0xfdu

typedef struct Tier1FixedIntervals Tier1FixedIntervals;
struct Tier1FixedIntervals
{
    const uint32_t* starts;
    const uint32_t* ends;
    const uint32_t* registers;
    const uint8_t* classes;
    uint32_t count;
};

typedef struct Tier1AllocationInput Tier1AllocationInput;
struct Tier1AllocationInput
{
    const uint32_t* starts;
    const uint32_t* ends;
    const uint32_t* values;
    const uint32_t* allowed_registers;
    const uint8_t* classes;
    // Optional columns. Required means the entire interval must have a register; impossible requests fail closed.
    const uint8_t* flags;
    const uint8_t* hints;
    // Optional: per interval, a value whose most recently assigned register the interval takes at its start where
    // that register is free (after `hints`, which only the scan honors); UINT32_MAX for none. Both paths honor it, so
    // that a value's separate intervals, a CFG's per-block ranges, can keep one register. The hinted value's intervals
    // must have this interval's class.
    const uint32_t* hint_values;
    // Optional, with hint_values: per interval, an interval of its class starting before it, whose register at its
    // start the interval takes first (UINT32_MAX for none): a block's entry can take a sibling block's convention, as
    // every successor of a dispatch loop's join does from the first, which no value's last register says. With
    // BUSTER_TIER1_ALLOCATE_HINT_EXIT, the named interval ends at or before this one starts, and its register at its end
    // is the one (#2553): a block's entry takes its values' places at the exit of a block that dominates it, and a phi
    // its operand's at a predecessor's. An interval hinted to its own value that names another value's recipe takes only
    // a register there: a recipe without one was recomputed, and the interval follows its own value instead (#2834).
    const uint32_t* hint_intervals;
    // Optional, with hint_intervals: per interval, an interval of its class starting before it, whose register at its
    // start the interval takes at its own start before its other hints, where that interval's value still holds it last
    // and it is free there (UINT32_MAX for none): a phi whose block passes it to a phi of its one successor takes the
    // place that phi's first interval took, where it is settled, rather than its operand's (#2734).
    const uint32_t* alternate_intervals;
    // Optional, with hint_intervals: per interval, an interval of its value starting no later than it, whose opening
    // register is the value's place where it continues after this interval's end (UINT32_MAX for none): the entry of its
    // block's successor, or the range that entry takes its opening from (#2774). Where that opening is the value's slot,
    // the edge stores the value there anyway, so the scan with required uses evicts it first once it has no use left.
    const uint32_t* continuation_intervals;
    // Optional, with hint_values (#2646): per interval, a register of its class it takes where no value hint names one
    // and the register is free (UINT8_MAX for none): the register a call reads it in, where the call is its last use, so
    // that the call's moves move nothing for it. It never evicts a value, and the hint is ignored where it isn't allowed.
    const uint8_t* register_hints;
    // Optional (#2767): per interval, registers of its allowed ones that it takes only where none of its others is free, and
    // never evicts another value for: a range live across a fixed register's sequence, which writes them, so that its
    // consumer would save the range's value around it. A class with any is the scan's.
    const uint32_t* avoided_registers;
    // Optional (#3824): per interval, nonzero where it rests in its value's slot at its start unless a use there requires
    // a register: it takes one at its next required use, as a range that waits does. A crowded dispatch loop's rarely used
    // values at its handlers' entries (tier1_cfg_dispatches), where loading each one on every dispatch edge for the few
    // handlers that read it cost more than those reads' own loads. The coloring has no such state: a class with a resting
    // interval takes the scan.
    const uint8_t* resting;
    const uint8_t* rematerializable;
    // Both use columns may be absent (next use then conservatively means interval end). Otherwise each slice is
    // sorted, contains positions inside its interval, and may be empty. Duplicate positions are legal.
    const uint32_t* use_offsets;
    const uint32_t* use_positions;
    // Optional byte per use: 1 requires a physical register at that position, 0 permits a memory/rematerialized
    // operand. Required uses trigger reload/resplit in the scan. A position denotes one simultaneous phase;
    // a producer uses separate input/output phases when the instruction may reuse a dying input register.
    const uint8_t* use_required;
    // Optional, with use_required (#2574): positions, nondecreasing, where the registers clobber_registers[class] lose
    // their values, as a call's definition phase does the caller-saved ones. Only a rematerializable interval there leaves
    // its register, for a recomputation where a required use next needs it; the consumer saves every other value around
    // the clobber itself. A clobber at an interval's start doesn't reach it: the clobber comes first.
    const uint32_t* clobbers;
    uint32_t clobber_count;
    uint32_t clobber_registers[BUSTER_TIER1_ALLOCATE_CLASSES];
    uint32_t use_count;
    uint32_t count;
    uint32_t value_count;
    uint32_t position_count;
    // Physical register bits. GPR bits 0..15; vector bits 0..15 or 0..31 as permitted by the output target; mask bits
    // 0..7 (k0 to k7) where the output target has AVX-512, else none. The producer excludes RSP and any frame/scratch
    // registers, k0 among them where it is the mask class's scratch; a value used as a write mask, which k0 can't be,
    // has k1 to k7 alone among its allowed registers. A zero class mask permits only spills.
    uint32_t registers[BUSTER_TIER1_ALLOCATE_CLASSES];
    // Optional (#3826): bit c, class c takes the scan even where its intervals would let the coloring take it. The coloring
    // gives a start the register of the interval that ended last at its level, which in a two-table permute (vpermt2d,
    // whose destination is its first table) is often the second table's, dying there: its kernel then saves that table in
    // the scratch register and copies the first into the destination, which the scan's choice avoids.
    uint32_t scan_classes;
    Tier1FixedIntervals fixed;
};

typedef enum Tier1AllocationError
{
    TIER1_ALLOCATION_OK,
    TIER1_ALLOCATION_INVALID,
    TIER1_ALLOCATION_CAPACITY,
    TIER1_ALLOCATION_CONSTRAINT,
} Tier1AllocationError;

typedef struct Tier1Allocation Tier1Allocation;
struct Tier1Allocation
{
    // Interval i owns fragments [fragment_offsets[i], fragment_offsets[i + 1]), in position order.
    uint32_t* fragment_offsets;
    uint32_t* starts;
    uint32_t* ends;
    uint8_t* kinds;
    uint8_t* registers;
    uint32_t fragment_count;
    uint32_t interval_count;
    // A direct selector view: UINT8_MAX unless every fragment of this value has one identical register.
    uint8_t* value_registers;
    uint32_t* spill_ids;
    uint32_t* spill_values;
    uint32_t spill_count;
    uint32_t vector_intervals;
    uint32_t scalar_intervals;
    uint32_t splits;
    uint32_t peak_pressure[BUSTER_TIER1_ALLOCATE_CLASSES];
    uint64_t retained_bytes;
    uint64_t scratch_bytes;
};

// #2538: another problem's verdict, taken inside an assignment (tier1_allocate_verdict): a problem over the same
// intervals but for the registers each may take (`allowed_registers`, one per interval) and its classes' `registers`,
// whether its own assignment would meet a constraint. `taken` says the verdict was taken (an input without hints or with
// fixed ranges takes none), `constraint` what it is.
typedef struct Tier1AllocationVerdict Tier1AllocationVerdict;
struct Tier1AllocationVerdict
{
    const uint32_t* allowed_registers;
    // The other problem's Tier1AllocationInput.resting (#3824), null for none.
    const uint8_t* resting;
    uint32_t registers[BUSTER_TIER1_ALLOCATE_CLASSES];
    bool taken;
    bool constraint;
};

typedef struct Tier1AllocationLocation Tier1AllocationLocation;
struct Tier1AllocationLocation
{
    uint32_t spill_id;
    uint8_t kind;
    uint8_t reg;
};

static bool tier1_allocation_input_valid(const Tier1AllocationInput* input)
{
    bool valid = input != 0;
    if (valid)
    {
        valid = input->count <= BUSTER_TIER1_ALLOCATE_MAX_INTERVALS && input->value_count <= BUSTER_TIER1_ALLOCATE_MAX_INPUTS && input->position_count <= BUSTER_TIER1_ALLOCATE_MAX_POSITIONS && input->fixed.count <= BUSTER_TIER1_ALLOCATE_MAX_INPUTS && input->use_count <= BUSTER_TIER1_ALLOCATE_MAX_USES;
        valid = valid && (input->registers[BUSTER_TIER1_ALLOCATE_GPR] & 0xffff0000u) == 0 && (input->registers[BUSTER_TIER1_ALLOCATE_MASK] & ~BUSTER_TIER1_ALLOCATE_MASK_REGISTERS) == 0;
        valid = valid && (input->count == 0 || (input->starts != 0 && input->ends != 0 && input->values != 0 && input->allowed_registers != 0 && input->classes != 0));
        valid = valid && (input->fixed.count == 0 || (input->fixed.starts != 0 && input->fixed.ends != 0 && input->fixed.registers != 0 && input->fixed.classes != 0));
        valid = valid && ((input->use_offsets == 0 && input->use_positions == 0 && input->use_count == 0) || (input->use_offsets != 0 && (input->use_count == 0 || input->use_positions != 0)));
        valid = valid && (input->use_required == 0 || input->use_offsets != 0);
        valid = valid && (input->clobber_count == 0 || (input->clobbers != 0 && input->use_required != 0 && input->clobber_count <= BUSTER_TIER1_ALLOCATE_MAX_INPUTS));
        for (uint32_t k = 0; valid && k < input->clobber_count; k += 1)
        {
            valid = input->clobbers[k] < input->position_count && (k == 0 || input->clobbers[k - 1] <= input->clobbers[k]);
        }
        for (uint32_t c = 0; valid && c < BUSTER_TIER1_ALLOCATE_CLASSES; c += 1)
        {
            valid = input->clobber_count == 0 || (input->clobber_registers[c] & ~input->registers[c]) == 0;
        }
        if (valid && input->use_offsets != 0)
        {
            valid = input->use_offsets[0] == 0 && input->use_offsets[input->count] == input->use_count;
        }
    }
    for (uint32_t i = 0; valid && i < input->count; i += 1)
    {
        valid = input->starts[i] < input->ends[i] && input->ends[i] <= input->position_count && input->values[i] < input->value_count && input->classes[i] < BUSTER_TIER1_ALLOCATE_CLASSES;
        valid = valid && (input->flags == 0 || (input->flags[i] & ~BUSTER_TIER1_ALLOCATE_REQUIRED) == 0) && (input->rematerializable == 0 || input->rematerializable[i] <= 1);
        if (valid)
        {
            valid = (input->allowed_registers[i] & ~input->registers[input->classes[i]]) == 0;
            valid = valid && (input->hints == 0 || input->hints[i] == UINT8_MAX || (input->hints[i] < 32 && ((input->allowed_registers[i] >> input->hints[i]) & 1) != 0));
        }
        if (valid && input->use_offsets != 0)
        {
            const uint32_t begin = input->use_offsets[i];
            const uint32_t end = input->use_offsets[i + 1];
            valid = begin <= end && end <= input->use_count;
            for (uint32_t use = begin; valid && use < end; use += 1)
            {
                const uint32_t position = input->use_positions[use];
                valid = position >= input->starts[i] && position < input->ends[i] && (use == begin || position >= input->use_positions[use - 1]);
                valid = valid && (input->use_required == 0 || input->use_required[use] <= 1);
            }
        }
    }
    for (uint32_t i = 0; valid && i < input->fixed.count; i += 1)
    {
        valid = input->fixed.starts[i] < input->fixed.ends[i] && input->fixed.ends[i] <= input->position_count && input->fixed.classes[i] < BUSTER_TIER1_ALLOCATE_CLASSES;
        valid = valid && (input->fixed.classes[i] != BUSTER_TIER1_ALLOCATE_GPR || (input->fixed.registers[i] & 0xffff0000u) == 0);
        valid = valid && (input->fixed.classes[i] != BUSTER_TIER1_ALLOCATE_MASK || (input->fixed.registers[i] & ~BUSTER_TIER1_ALLOCATE_MASK_FILE) == 0);
    }
    return valid;
}

static uint32_t tier1_allocation_next_use(const Tier1AllocationInput* input, uint32_t interval, uint32_t position)
{
    uint32_t result = input->ends[interval];
    if (input->use_offsets != 0)
    {
        uint32_t first = input->use_offsets[interval];
        uint32_t end = input->use_offsets[interval + 1];
        while (first < end)
        {
            const uint32_t middle = first + (end - first) / 2;
            if (input->use_positions[middle] < position)
            {
                first = middle + 1;
            }
            else
            {
                end = middle;
            }
        }
        if (first < input->use_offsets[interval + 1])
        {
            result = input->use_positions[first];
        }
    }
    return result;
}

static uint8_t tier1_allocation_spill_kind(const Tier1AllocationInput* input, uint32_t interval)
{
    return input->rematerializable != 0 && input->rematerializable[interval] != 0 ? BUSTER_TIER1_ALLOCATE_REMATERIALIZE : BUSTER_TIER1_ALLOCATE_SPILL;
}

// Whether a clobber (#2574) lies inside (start, end): one at the start precedes the interval's start event.
static bool tier1_allocation_clobbered(const Tier1AllocationInput* input, uint32_t start, uint32_t end)
{
    uint32_t low = 0;
    uint32_t high = input->clobber_count;
    while (low < high)
    {
        const uint32_t middle = low + (high - low) / 2;
        low = input->clobbers[middle] <= start ? middle + 1 : low;
        high = input->clobbers[middle] <= start ? high : middle;
    }
    return low < input->clobber_count && input->clobbers[low] < end;
}

// Scalar decisions are bounded by 32 physical registers, not by the number of previously seen intervals. An interval
// frees its register at its end event, unless an eviction gave the register to another interval (active[r] says
// whose it is); ends precede starts at one position, so adjacent half-open intervals still share registers.
// Fixed clobbers restrict a whole interval; splitting around call sites belongs in the producer's machine ranges.
// The register a hinted value holds last, or UINT8_MAX: `last` is null without hint_values. With hint_intervals, `last`'s
// value_count + 1 bytes are followed by each interval's opening register, which the scans and the coloring write as
// each interval starts, then by each one's closing register, which they write as it ends (#2553); either is
// BUSTER_TIER1_ALLOCATE_MEMORY_HINT where the interval had no register there, as one evicted where it starts has none
// (#2774). Then come value_count + 1 bytes of each
// value's first register, which the scan with required uses writes (tier1_allocation_firsts, #2768).
// An interval's hint by values: a named interval's opening or closing, its own value's place, or its hint value's.
static uint8_t tier1_allocation_valued_hint(const Tier1AllocationInput* columns, const uint8_t* last, uint32_t interval)
{
    const uint32_t value = last != 0 ? columns->hint_values[interval] : UINT32_MAX;
    const uint32_t named = last != 0 && columns->hint_intervals != 0 ? columns->hint_intervals[interval] : UINT32_MAX;
    const uint64_t closings = (named & BUSTER_TIER1_ALLOCATE_HINT_EXIT) != 0 ? columns->count : 0;
    const uint8_t opening = named != UINT32_MAX ? last[(uint64_t)columns->value_count + 1 + closings + (named & ~BUSTER_TIER1_ALLOCATE_HINT_EXIT)] : UINT8_MAX;
    // A hinted interval whose own value already had a place, in an interval earlier in layout, keeps it: a loop's header
    // after its body takes the register the body gave its phi, not its operand's.
    const uint8_t own = value != UINT32_MAX ? last[columns->values[interval]] : UINT8_MAX;
    // An interval hinted to its own value that names another value's recipe (tier1_cfg_body_hints, #2834) takes the
    // recipe's register only: a recipe without one there was recomputed, not stored, and its place says nothing of this
    // value's slot. A phi of sqlite3RunParser's loop, named to the constant that enters it, rested in its slot through
    // the loop and its back edge stored it there on every token.
    const uint32_t earlier = named & ~BUSTER_TIER1_ALLOCATE_HINT_EXIT;
    const bool borrowed = named != UINT32_MAX && value == columns->values[interval] && columns->values[earlier] != value;
    const bool recomputed = borrowed && opening >= 32 && tier1_allocation_spill_kind(columns, earlier) == BUSTER_TIER1_ALLOCATE_REMATERIALIZE;
    const bool named_place = opening != UINT8_MAX && opening != BUSTER_TIER1_ALLOCATE_CLOBBERED && !recomputed;
    return named_place ? opening : own != UINT8_MAX ? own : value != UINT32_MAX ? last[value] : UINT8_MAX;
}

// tier1_allocation_valued_hint's, or where it names none, the register its consumer reads it in (#2646), and in
// *registered whether it is that register hint alone, which evicts nothing.
static uint8_t tier1_allocation_value_hint_registered(const Tier1AllocationInput* columns, const uint8_t* last, uint32_t interval, bool* registered)
{
    const uint8_t valued = tier1_allocation_valued_hint(columns, last, interval);
    const uint8_t named_register = last != 0 && columns->register_hints != 0 ? columns->register_hints[interval] : UINT8_MAX;
    *registered = valued == UINT8_MAX && named_register != UINT8_MAX;
    return valued != UINT8_MAX ? valued : named_register;
}

// The registers an interval takes from `pool`, of the free ones it may take: those it doesn't avoid, where any is left (#2767).
static uint32_t tier1_allocation_preferred(const Tier1AllocationInput* columns, uint32_t interval, uint32_t pool)
{
    const uint32_t kept = columns->avoided_registers != 0 ? pool & ~columns->avoided_registers[interval] : pool;
    return kept != 0 ? kept : pool;
}

// An interval's hinted register at its start: the register its alternate interval opened with, where its value holds
// that one still, a settled place, and it is among `free`'s; else tier1_allocation_value_hint_registered's, whose
// *registered says whether it is a register hint alone (#2646).
static uint8_t tier1_allocation_start_hint_registered(const Tier1AllocationInput* columns, const uint8_t* last, uint32_t interval, uint32_t free, bool* registered)
{
    const uint32_t alternate = last != 0 && columns->hint_intervals != 0 && columns->alternate_intervals != 0 ? columns->alternate_intervals[interval] : UINT32_MAX;
    const uint8_t opened = alternate != UINT32_MAX ? last[(uint64_t)columns->value_count + 1 + alternate] : UINT8_MAX;
    const uint8_t preferred = opened < 32 && last[columns->values[alternate]] == opened ? opened : UINT8_MAX;
    const bool taken = preferred < 32 && ((free >> preferred) & 1) != 0;
    *registered = false;
    return taken ? preferred : tier1_allocation_value_hint_registered(columns, last, interval, registered);
}

static uint8_t tier1_allocation_start_hint(const Tier1AllocationInput* columns, const uint8_t* last, uint32_t interval, uint32_t free)
{
    bool registered = false;
    return tier1_allocation_start_hint_registered(columns, last, interval, free, &registered);
}

static void tier1_allocation_note_opening(const Tier1AllocationInput* columns, uint8_t* last, uint32_t interval, uint32_t chosen)
{
    if (last != 0 && columns->hint_intervals != 0)
    {
        last[(uint64_t)columns->value_count + 1 + interval] = chosen < 32 ? (uint8_t)chosen : BUSTER_TIER1_ALLOCATE_MEMORY_HINT;
    }
}

// An interval's register as it ends, or none (#2553): read by the intervals that name it with BUSTER_TIER1_ALLOCATE_HINT_EXIT.
// An interval a clobber last evicted ends with no hint (#2735): the range after it shouldn't wait in memory because a call
// took the register, as luaV_execute's dispatch join would for disptab, which a handler's call evicts.
static void tier1_allocation_note_closing(const Tier1AllocationInput* columns, uint8_t* last, uint32_t interval, uint32_t held)
{
    if (last != 0 && columns->hint_intervals != 0)
    {
        uint8_t* closing = &last[(uint64_t)columns->value_count + 1 + columns->count + interval];
        *closing = held < 32 ? (uint8_t)held : *closing == BUSTER_TIER1_ALLOCATE_CLOBBERED ? UINT8_MAX : BUSTER_TIER1_ALLOCATE_MEMORY_HINT;
    }
}

// Each value's first register in the scan with required uses, UINT8_MAX before it has one (#2768): the register its
// value's other paths most likely hold it in, which a range that waits in its slot takes where it is free.
static uint8_t* tier1_allocation_firsts(const Tier1AllocationInput* columns, uint8_t* last)
{
    return last + (uint64_t)columns->value_count + 1 + (columns->hint_intervals != 0 ? 2 * (uint64_t)columns->count : 0);
}

// The hint bytes `last` holds: each value's, then each interval's opening and closing register with hint_intervals, then
// each value's first register.
static uint64_t tier1_allocation_hint_bytes(const Tier1AllocationInput* columns)
{
    return 2 * ((uint64_t)columns->value_count + 1) + (columns->hint_intervals != 0 ? 2 * (uint64_t)columns->count : 0);
}

static inline __attribute__((always_inline)) bool tier1_allocate_scan(const Tier1AllocationInput* input, uint32_t class, const uint32_t* events, uint32_t event_count, const uint32_t* allowed, uint8_t* regs, uint32_t* split, uint8_t* kinds, uint8_t* last)
{
    // A local copy keeps the column pointers in registers: under -fno-strict-aliasing every store below could change
    // *input, and clang would reload them after each one.
    const Tier1AllocationInput columns = *input;
    uint32_t active[32];
    for (uint32_t r = 0; r < 32; r += 1)
    {
        active[r] = UINT32_MAX;
    }
    uint32_t occupied = 0;
    bool valid = true;
    for (uint32_t e = 0; valid && e < event_count; e += 1)
    {
        const uint32_t interval = events[e] >> 1;
        if ((events[e] & BUSTER_TIER1_ALLOCATE_USE_EVENT) == 0 && columns.classes[interval] == class)
        {
            if ((events[e] & 1) == 0)
            {
                const uint32_t r = regs[interval];
                const bool held = r < 32 && active[r] == interval;
                if (held)
                {
                    active[r] = UINT32_MAX;
                    occupied &= ~(1u << r);
                }
                tier1_allocation_note_closing(&columns, last, interval, held ? r : UINT32_MAX);
            }
            else
            {
                const uint32_t position = columns.starts[interval];
                const uint32_t free = ~occupied & allowed[interval];
                // The registers it doesn't avoid first (#2767), its hints among them.
                const uint32_t pool = tier1_allocation_preferred(&columns, interval, free);
                const uint8_t follow = tier1_allocation_start_hint(&columns, last, interval, pool);
                uint32_t chosen = UINT32_MAX;
                if (free != 0)
                {
                    chosen = (uint32_t)__builtin_ctz(pool);
                    if (columns.hints != 0 && columns.hints[interval] != UINT8_MAX && ((free >> columns.hints[interval]) & 1) != 0)
                    {
                        chosen = columns.hints[interval];
                    }
                    else if (follow < 32 && ((pool >> follow) & 1) != 0)
                    {
                        chosen = follow;
                    }
                }
                else
                {
                    const bool required = columns.flags != 0 && (columns.flags[interval] & BUSTER_TIER1_ALLOCATE_REQUIRED) != 0;
                    uint32_t farthest = tier1_allocation_next_use(&columns, interval, position);
                    for (uint32_t r = 0; r < 32; r += 1)
                    {
                        const uint32_t other = active[r];
                        if (((allowed[interval] >> r) & 1) != 0 && other != UINT32_MAX && (columns.flags == 0 || (columns.flags[other] & BUSTER_TIER1_ALLOCATE_REQUIRED) == 0))
                        {
                            const uint32_t next = tier1_allocation_next_use(&columns, other, position);
                            if ((required && chosen == UINT32_MAX) || next > farthest)
                            {
                                chosen = r;
                                farthest = next;
                            }
                        }
                    }
                    if (chosen != UINT32_MAX)
                    {
                        const uint32_t victim = active[chosen];
                        split[victim] = position;
                        kinds[victim] = tier1_allocation_spill_kind(&columns, victim);
                    }
                    else if (required)
                    {
                        valid = false;
                    }
                }
                tier1_allocation_note_opening(&columns, last, interval, chosen);
                if (chosen != UINT32_MAX)
                {
                    regs[interval] = (uint8_t)chosen;
                    active[chosen] = interval;
                    occupied |= 1u << chosen;
                    if (last != 0)
                    {
                        last[columns.values[interval]] = (uint8_t)chosen;
                    }
                }
                else
                {
                    split[interval] = position;
                    kinds[interval] = tier1_allocation_spill_kind(&columns, interval);
                }
            }
        }
    }
    return valid;
}

typedef struct Tier1AllocationPiece Tier1AllocationPiece;
struct Tier1AllocationPiece
{
    uint32_t start;
    uint32_t end;
    uint32_t next;
    uint8_t reg;
    uint8_t kind;
};

typedef struct Tier1AllocationPieces Tier1AllocationPieces;
struct Tier1AllocationPieces
{
    Tier1AllocationPiece* pieces;
    uint32_t* heads;
    uint32_t* tails;
    uint32_t count;
};

static void tier1_allocation_finish_piece(Tier1AllocationPieces* pieces, uint32_t interval, uint32_t start, uint32_t end, uint8_t kind, uint8_t reg)
{
    if (start < end)
    {
        const uint32_t id = pieces->count;
        pieces->count += 1;
        pieces->pieces[id] = (Tier1AllocationPiece){
            .start = start,
            .end = end,
            .next = UINT32_MAX,
            .reg = reg,
            .kind = kind,
        };
        if (pieces->heads[interval] == UINT32_MAX)
        {
            pieces->heads[interval] = id;
        }
        else
        {
            pieces->pieces[pieces->tails[interval]].next = id;
        }
        pieces->tails[interval] = id;
    }
}

static void tier1_allocation_note_opening(const Tier1AllocationInput* columns, uint8_t* last, uint32_t interval, uint32_t chosen);

// An eviction of `victim` at `position` into `kind`: its register fragment ends there. A recomputable value that has held
// its register since its interval's start, where no use read it, is recomputed from that start instead (#2618), where
// `unread` allows it: its block's entry, and the edges into it, then keep no register for it, and its opening becomes the
// memory hint, so that a range taking its block's entry convention rests too. A call's clobber keeps the fragment: a
// dispatch loop's handler that calls before its first read would make every handler recompute the table on entry.
static void tier1_allocation_evict(const Tier1AllocationInput* columns, Tier1AllocationPieces* pieces, uint32_t victim, uint32_t position, uint32_t* begins, uint8_t* kinds, uint8_t* regs, uint8_t* last, uint8_t kind, bool unread)
{
    const uint32_t first = columns->use_offsets[victim] < columns->use_offsets[victim + 1] ? columns->use_positions[columns->use_offsets[victim]] : UINT32_MAX;
    const bool undone = unread && kind == BUSTER_TIER1_ALLOCATE_REMATERIALIZE && kinds[victim] == BUSTER_TIER1_ALLOCATE_REGISTER && begins[victim] == columns->starts[victim] && first >= position;
    // An interval evicted where it starts never held the register it took there: its opening, which the ranges that name
    // it follow, is its slot too (#2774). Lua's first handler gave cl's entry range r13 and evicted it there for i, and the
    // dispatch's join, which takes that handler's openings, then took r13 for cl, only for i to evict it again.
    const bool empty = kinds[victim] == BUSTER_TIER1_ALLOCATE_REGISTER && begins[victim] == position && position == columns->starts[victim];
    if (undone || empty)
    {
        tier1_allocation_note_opening(columns, last, victim, UINT32_MAX);
    }
    if (!undone)
    {
        tier1_allocation_finish_piece(pieces, victim, begins[victim], position, kinds[victim], regs[victim]);
        begins[victim] = position;
    }
    kinds[victim] = kind;
    regs[victim] = UINT8_MAX;
    // A later eviction is no clobber's: the closing is noted as usual unless the clobber site marks it again.
    uint8_t* closing = last != 0 && columns->hint_intervals != 0 ? &last[(uint64_t)columns->value_count + 1 + columns->count + victim] : 0;
    if (closing != 0 && *closing == BUSTER_TIER1_ALLOCATE_CLOBBERED)
    {
        *closing = UINT8_MAX;
    }
}

static bool tier1_allocation_required_at(const Tier1AllocationInput* input, uint32_t interval, uint32_t position)
{
    bool required = input->flags != 0 && (input->flags[interval] & BUSTER_TIER1_ALLOCATE_REQUIRED) != 0;
    if (!required && input->use_required != 0)
    {
        uint32_t first = input->use_offsets[interval];
        uint32_t end = input->use_offsets[interval + 1];
        while (first < end)
        {
            const uint32_t middle = first + (end - first) / 2;
            if (input->use_positions[middle] < position)
            {
                first = middle + 1;
            }
            else
            {
                end = middle;
            }
        }
        while (first < input->use_offsets[interval + 1] && input->use_positions[first] == position)
        {
            required |= input->use_required[first] != 0;
            first += 1;
        }
    }
    return required;
}

// Whether register `r` (in `occupied`) holds a recomputable interval that no use requires at `position` (#2618): such an
// interval gives its register to a value without a recipe whose hint names it, recomputed at its next required use.
static bool tier1_allocation_yields(const Tier1AllocationInput* columns, const uint32_t* active, uint32_t occupied, uint32_t r, uint32_t position)
{
    const uint32_t holder = r < 32 && ((occupied >> r) & 1) != 0 ? active[r] : UINT32_MAX;
    return holder != UINT32_MAX && tier1_allocation_spill_kind(columns, holder) == BUSTER_TIER1_ALLOCATE_REMATERIALIZE && !tier1_allocation_required_at(columns, holder, position);
}

// Whether `interval`, whose next use from here is `next`, has none left and continues after its end in its value's slot
// (#2774): its continuation opened without a register, so the edge after it stores the value there anyway, and evicting
// it here only moves that store.
static bool tier1_allocation_stored_after(const Tier1AllocationInput* columns, const uint8_t* last, uint32_t interval, uint32_t next)
{
    const uint32_t continued = last != 0 && columns->hint_intervals != 0 && columns->continuation_intervals != 0 ? columns->continuation_intervals[interval] : UINT32_MAX;
    return continued != UINT32_MAX && next == columns->ends[interval] && last[(uint64_t)columns->value_count + 1 + continued] == BUSTER_TIER1_ALLOCATE_MEMORY_HINT;
}

// Reload at required uses, with the same next-use eviction rule as the simpler scan. All values needed at the
// current position are pinned before processing any one event, so input order cannot evict a simultaneous operand.
// Each start/use creates at most two transitions (its own and its victim's), bounding the temporary piece capacity.
static inline __attribute__((always_inline)) bool tier1_allocate_scan_uses(const Tier1AllocationInput* input, uint32_t class, const uint32_t* events, uint32_t event_count, const uint32_t* use_intervals, const uint32_t* allowed, const uint32_t* weights, uint8_t* regs, uint32_t* begins, uint8_t* kinds, Tier1AllocationPieces* pieces, uint8_t* last)
{
    // As in tier1_allocate_scan: column pointers in registers, and registers freed at end events. An evicted interval
    // has no register (regs is UINT8_MAX) until a required use reloads it, so the active[r] check guards its end.
    const Tier1AllocationInput columns = *input;
    uint32_t active[32];
    for (uint32_t r = 0; r < 32; r += 1)
    {
        active[r] = UINT32_MAX;
    }
    for (uint32_t i = 0; i < columns.count; i += 1)
    {
        if (columns.classes[i] == class)
        {
            begins[i] = columns.starts[i];
            kinds[i] = tier1_allocation_spill_kind(&columns, i);
        }
    }
    uint32_t occupied = 0;
    // The registers the intervals starting at claims_at continue in (their hints), each claimed by the first of them
    // that wants it while it is free: an interval without one there takes another, so that it doesn't push a value
    // that keeps its register into another one, and that one's value into a third, as layout order would.
    uint32_t claimed = 0;
    uint32_t claims_at = UINT32_MAX;
    uint32_t claimers[32];
    bool valid = true;
    for (uint32_t e = 0; valid && e < event_count; e += 1)
    {
        const bool use_event = (events[e] & BUSTER_TIER1_ALLOCATE_USE_EVENT) != 0;
        const uint32_t use = events[e] & ~BUSTER_TIER1_ALLOCATE_USE_EVENT;
        // A clobber (#2574): its event follows the uses' (use_count + its index), before the starts at its position.
        const bool clobber_event = use_event && use >= columns.use_count;
        const uint32_t interval = clobber_event ? UINT32_MAX : use_event ? use_intervals[use] : events[e] >> 1;
        const bool end_event = !use_event && (events[e] & 1) == 0;
        if (clobber_event)
        {
            // Each recomputable value in a clobbered register leaves it, as an eviction does: a recomputation, no store,
            // where its next required use takes a register again. A value required here keeps it, which its consumer saves.
            const uint32_t position = columns.clobbers[use - columns.use_count];
            for (uint32_t left = occupied & columns.clobber_registers[class]; left != 0; left &= left - 1)
            {
                const uint32_t r = (uint32_t)__builtin_ctz(left);
                const uint32_t victim = active[r];
                if (tier1_allocation_spill_kind(&columns, victim) == BUSTER_TIER1_ALLOCATE_REMATERIALIZE && !tier1_allocation_required_at(&columns, victim, position))
                {
                    tier1_allocation_evict(&columns, pieces, victim, position, begins, kinds, regs, last, BUSTER_TIER1_ALLOCATE_REMATERIALIZE, false);
                    if (last != 0 && columns.hint_intervals != 0)
                    {
                        last[(uint64_t)columns.value_count + 1 + columns.count + victim] = BUSTER_TIER1_ALLOCATE_CLOBBERED;
                    }
                    active[r] = UINT32_MAX;
                    occupied &= ~(1u << r);
                }
            }
        }
        else if (last != 0 && !use_event && !end_event && columns.classes[interval] == class && columns.starts[interval] != claims_at)
        {
            // Ends precede starts at a position, so the run of starts from here is every one at it.
            claims_at = columns.starts[interval];
            claimed = 0;
            for (uint32_t k = e; k < event_count && (events[k] & (BUSTER_TIER1_ALLOCATE_USE_EVENT | 1)) == 1 && columns.starts[events[k] >> 1] == claims_at; k += 1)
            {
                const uint32_t other = events[k] >> 1;
                // A register it avoids (#2767) is no claim where it may take another.
                const uint32_t claimable = columns.classes[other] == class ? tier1_allocation_preferred(&columns, other, ~occupied & allowed[other] & ~claimed) : 0;
                const uint8_t want = columns.classes[other] == class ? tier1_allocation_start_hint(&columns, last, other, claimable) : UINT8_MAX;
                const bool unused = columns.use_offsets[other] == columns.use_offsets[other + 1] && !tier1_allocation_required_at(&columns, other, claims_at);
                const bool resting = unused && (tier1_allocation_spill_kind(&columns, other) == BUSTER_TIER1_ALLOCATE_REMATERIALIZE || want == BUSTER_TIER1_ALLOCATE_MEMORY_HINT);
                if (!resting && want < 32 && ((claimable >> want) & 1) != 0)
                {
                    claimed |= 1u << want;
                    claimers[want] = other;
                }
            }
        }
        if (end_event && columns.classes[interval] == class)
        {
            const uint32_t r = regs[interval];
            const bool held = r < 32 && active[r] == interval;
            if (held)
            {
                active[r] = UINT32_MAX;
                occupied &= ~(1u << r);
            }
            tier1_allocation_note_closing(&columns, last, interval, held ? r : UINT32_MAX);
        }
        else if (!clobber_event && !end_event && columns.classes[interval] == class && (!use_event || kinds[interval] != BUSTER_TIER1_ALLOCATE_REGISTER))
        {
            const uint32_t position = use_event ? columns.use_positions[use] : columns.starts[interval];
            const bool required = tier1_allocation_required_at(&columns, interval, position);
            const bool starting = !use_event && position == claims_at;
            // At its start, an interval with an alternate (#2734) takes it where no other interval starting here claimed it.
            uint32_t others = 0;
            for (uint32_t left = starting && columns.alternate_intervals != 0 && columns.alternate_intervals[interval] != UINT32_MAX ? claimed : 0; left != 0; left &= left - 1)
            {
                const uint32_t r = (uint32_t)__builtin_ctz(left);
                others |= claimers[r] != interval ? 1u << r : 0;
            }
            bool registered = false;
            const uint8_t follow = use_event ? tier1_allocation_value_hint_registered(&columns, last, interval, &registered) :
                                               tier1_allocation_start_hint_registered(&columns, last, interval, tier1_allocation_preferred(&columns, interval, ~occupied & allowed[interval] & ~others), &registered);
            // A register the interval avoids (#2767) is taken only as the last free one, never from a recipe.
            const uint32_t avoided = columns.avoided_registers != 0 ? columns.avoided_registers[interval] : 0;
            const bool recomputed = tier1_allocation_spill_kind(&columns, interval) == BUSTER_TIER1_ALLOCATE_REMATERIALIZE;
            // An unused recipe may keep an unclaimed free register, preserving a hoisted definition without taking
            // a continuing value's register. It never evicts one; an unused value last in memory stays there, and so
            // does an unused recipe hinted to a range's opening that took no register (#2618, `rests` below).
            const bool idle = !use_event && !required && columns.use_offsets[interval] == columns.use_offsets[interval + 1] && (recomputed || follow == BUSTER_TIER1_ALLOCATE_MEMORY_HINT);
            // A value without a recipe takes its value's hinted register (no static hint of its own overriding it) from a
            // recipe no use requires here (#2618), unless another interval starting here claimed it: the recipe leaves it as
            // an eviction does, recomputed at its next required use. Where a recipe holds the register an edge or a block's entry would keep a loop's value in, the value took
            // another one, and the edges moved it back (luaV_execute's frame objects' addresses and Tier 1's constants).
            // A register hint alone (#2646) evicts nothing.
            const bool hinted = (columns.hints == 0 || columns.hints[interval] == UINT8_MAX) && !registered;
            if (hinted && !idle && !recomputed && follow < 32 && ((allowed[interval] >> follow) & 1) != 0 && ((avoided >> follow) & 1) == 0 && !(starting && ((claimed >> follow) & 1) != 0 && claimers[follow] != interval) &&
                tier1_allocation_yields(&columns, active, occupied, follow, position))
            {
                const uint32_t victim = active[follow];
                tier1_allocation_evict(&columns, pieces, victim, position, begins, kinds, regs, last, BUSTER_TIER1_ALLOCATE_REMATERIALIZE, true);
                active[follow] = UINT32_MAX;
                occupied &= ~(1u << follow);
            }
            const uint32_t free = ~occupied & allowed[interval];
            const uint32_t mine = starting && follow < 32 && ((claimed >> follow) & 1) != 0 && claimers[follow] == interval ? 1u << follow : 0;
            const uint32_t open = free & ~(starting ? claimed & ~mine : 0);
            claimed &= ~mine;
            uint32_t chosen = UINT32_MAX;
            // An unused recipe rests where its hint is another range's opening that took no register: the convention of the
            // block it takes, whose edges then recompute nothing for it (hexFunc's header, after its body).
            const uint32_t named = last != 0 && columns.hint_intervals != 0 ? columns.hint_intervals[interval] : UINT32_MAX;
            const bool rests = follow == BUSTER_TIER1_ALLOCATE_MEMORY_HINT && named != UINT32_MAX && (named & BUSTER_TIER1_ALLOCATE_HINT_EXIT) == 0;
            // A range waits in memory for its next required use, where its hint is memory, rather than take a register at its
            // start:
            // - a recipe, whose last range ended in memory: its first read gives it one. jsonLookupStep's sqlite3CtypeMap,
            //   read past a loop, otherwise took the register the loop's frame address followed and made each iteration swap
            //   them (#2618). A closing a call emptied gives no such hint (tier1_allocation_note_closing);
            // - a range that continues a value without one (hinted to its own value: a block's entry, not a phi's
            //   definition), which was last in its slot, as an unused one rests (#2768), unless its value's first register
            //   is free: whatever register was free at the block's start, which edges then reloaded the value into, held it
            //   to the blocks after, where the value's paths meet in the first one. Lua's OP_GETTABUP reloaded pc into i's
            //   register after its call, and the fetch swapped the two through r11. Not where its hint names another value's
            //   range (tier1_cfg_body_hints, #2784): that value's slot says nothing of this one's.
            const uint8_t first = follow == BUSTER_TIER1_ALLOCATE_MEMORY_HINT ? tier1_allocation_firsts(&columns, last)[columns.values[interval]] : UINT8_MAX;
            const bool settled = first < 32 && ((tier1_allocation_preferred(&columns, interval, open) >> first) & 1) != 0;
            const bool memory = follow == BUSTER_TIER1_ALLOCATE_MEMORY_HINT && !use_event && !required;
            // Without hints (`last` null) there are no hint values to read, and no memory hint.
            const bool own = memory && columns.hint_values[interval] == columns.values[interval] && (named == UINT32_MAX || columns.values[named & ~BUSTER_TIER1_ALLOCATE_HINT_EXIT] == columns.values[interval]);
            // And a range the producer rests in its slot (`resting`, #3824) waits, whatever its hint.
            const bool resting = columns.resting != 0 && columns.resting[interval] != 0 && !use_event && !required;
            const bool waits = (memory && (recomputed || (!settled && own))) || resting;
            if ((idle && (!recomputed || open == 0 || rests)) || waits)
            {
            }
            else if (open != 0 || (free != 0 && required))
            {
                const uint32_t pool = tier1_allocation_preferred(&columns, interval, open != 0 ? open : free);
                const uint32_t hint_pool = idle ? pool : free;
                chosen = (uint32_t)__builtin_ctz(pool);
                if (columns.hints != 0 && columns.hints[interval] != UINT8_MAX && ((hint_pool >> columns.hints[interval]) & 1) != 0)
                {
                    chosen = columns.hints[interval];
                }
                else if (follow < 32 && ((pool >> follow) & 1) != 0)
                {
                    chosen = follow;
                }
                else if (first < 32 && ((pool >> first) & 1) != 0)
                {
                    chosen = first;
                }
            }
            else
            {
                // The victim: one with no use left that continues in its slot first (#2774), whose eviction only moves the store
                // the edge after it would make; then a recomputable value, then the farthest next use, then the fewest uses.
                // Lua's fetch after OP_GETTABUP's call evicted trap, whose phi has no uses, for i, and its edge stored cl,
                // moved i into cl's register and reloaded trap.
                uint32_t farthest = tier1_allocation_next_use(&columns, interval, position);
                bool cheapest = recomputed;
                bool storing = false;
                uint32_t lightest = weights[columns.values[interval]];
                for (uint32_t r = 0; r < 32; r += 1)
                {
                    const uint32_t victim = active[r];
                    if (((allowed[interval] >> r) & 1) != 0 && victim != UINT32_MAX && !tier1_allocation_required_at(&columns, victim, position))
                    {
                        const uint32_t next = tier1_allocation_next_use(&columns, victim, position);
                        const bool stored = tier1_allocation_stored_after(&columns, last, victim, next);
                        const bool cheap = tier1_allocation_spill_kind(&columns, victim) == BUSTER_TIER1_ALLOCATE_REMATERIALIZE;
                        const uint32_t weight = weights[columns.values[victim]];
                        const bool ranked = (cheap && !cheapest) || (cheap == cheapest && (next > farthest || (next == farthest && weight < lightest)));
                        const bool better = (stored && !storing) || (stored == storing && ranked);
                        if ((required && chosen == UINT32_MAX) || better)
                        {
                            chosen = r;
                            farthest = next;
                            cheapest = cheap;
                            storing = stored;
                            lightest = weight;
                        }
                    }
                }
                if (chosen != UINT32_MAX)
                {
                    const uint32_t victim = active[chosen];
                    tier1_allocation_evict(&columns, pieces, victim, position, begins, kinds, regs, last, tier1_allocation_spill_kind(&columns, victim), true);
                    if (last != 0 && kinds[victim] == BUSTER_TIER1_ALLOCATE_SPILL)
                    {
                        last[columns.values[victim]] = BUSTER_TIER1_ALLOCATE_MEMORY_HINT;
                    }
                }
                else if (required)
                {
                    valid = false;
                }
            }
            if (!use_event)
            {
                tier1_allocation_note_opening(&columns, last, interval, chosen);
            }
            if (chosen != UINT32_MAX)
            {
                tier1_allocation_finish_piece(pieces, interval, begins[interval], position, kinds[interval], regs[interval]);
                begins[interval] = position;
                kinds[interval] = BUSTER_TIER1_ALLOCATE_REGISTER;
                regs[interval] = (uint8_t)chosen;
                active[chosen] = interval;
                occupied |= 1u << chosen;
                if (last != 0)
                {
                    uint8_t* firsts = tier1_allocation_firsts(&columns, last);
                    last[columns.values[interval]] = (uint8_t)chosen;
                    firsts[columns.values[interval]] = firsts[columns.values[interval]] == UINT8_MAX ? (uint8_t)chosen : firsts[columns.values[interval]];
                }
            }
            else if (last != 0 && !use_event && !recomputed)
            {
                last[columns.values[interval]] = BUSTER_TIER1_ALLOCATE_MEMORY_HINT;
            }
        }
    }
    for (uint32_t i = 0; valid && i < columns.count; i += 1)
    {
        if (columns.classes[i] == class)
        {
            tier1_allocation_finish_piece(pieces, i, begins[i], columns.ends[i], kinds[i], regs[i]);
        }
    }
    return valid;
}

// The class's events in order, one level per pressure: an end at level d deposits its interval's register there,
// and the next start at level d takes it (the most recent end no other start has taken); a start at a level no end
// has reached takes a fresh register. A start's partner started earlier, so its register is final when the two are
// matched, and each register is resolved in this one pass. It replaced a prefix sum of the deltas and pointer
// jumping over the partners, which recomputed what this loop knows (docs/tier1-allocation.md, "Assignment").
//
// With hint_values (`last` not null), a start whose hinted register is free takes it instead: from the level above
// that holds it, which then holds the register the rule would have taken, or as a fresh one, which makes a register
// taken from this level fresh again. Every level from the current one up then still holds a free register or none,
// and every level below none, so an end never overwrites a deposit and a start never runs out of registers while the
// class's pressure fits. In tier1_allocate_body's copy without hints, `last` is a constant null and this is the rule's
// loop alone.
static inline __attribute__((always_inline)) void tier1_allocation_color(const Tier1AllocationInput* input, uint32_t class, const uint32_t* events, uint32_t event_count, uint8_t* regs, uint8_t* last)
{
    uint8_t ended[32];
    uint32_t available = input->registers[class];
    uint32_t deposited = 0;
    uint32_t level = 0;
    memset(ended, UINT8_MAX, sizeof(ended));
    for (uint32_t e = 0; e < event_count; e += 1)
    {
        const uint32_t interval = events[e] >> 1;
        if ((events[e] & 1) == 0)
        {
            level -= 1;
            ended[level] = regs[interval];
            deposited |= last != 0 ? 1u << regs[interval] : 0;
            tier1_allocation_note_closing(input, last, interval, regs[interval]);
        }
        else if (last == 0)
        {
            uint8_t r = ended[level];
            if (r != UINT8_MAX)
            {
                ended[level] = UINT8_MAX;
            }
            else
            {
                r = (uint8_t)__builtin_ctz(available);
                available &= available - 1;
            }
            regs[interval] = r;
            level += 1;
        }
        else
        {
            uint8_t r = ended[level];
            const bool waiting = r != UINT8_MAX;
            if (!waiting)
            {
                r = (uint8_t)__builtin_ctz(available);
            }
            // The free registers it doesn't avoid (#2767), where any is: its hint among them, else the level's where it
            // doesn't avoid that one, else the lowest of them, each taken as a hint is. Without avoided ones, the hint where
            // it is free, else the level's.
            const uint32_t free = available | deposited;
            const uint32_t avoided = input->avoided_registers != 0 ? input->avoided_registers[interval] : 0;
            const uint32_t preferred = (free & ~avoided) != 0 ? free & ~avoided : free;
            const uint8_t hint = tier1_allocation_start_hint(input, last, interval, preferred);
            const uint8_t follow = hint < 32 && ((preferred >> hint) & 1) != 0 ? hint : ((preferred >> r) & 1) != 0 ? r : (uint8_t)__builtin_ctz(preferred);
            if (follow != r)
            {
                if (((deposited >> follow) & 1) != 0)
                {
                    uint32_t k = level + 1;
                    while (ended[k] != follow)
                    {
                        k += 1;
                    }
                    ended[k] = r;
                    deposited |= 1u << r;
                    available &= ~(1u << r);
                }
                else
                {
                    available = (available & ~(1u << follow)) | (waiting ? 1u << r : 0);
                    deposited &= ~(waiting ? 1u << r : 0);
                }
                deposited &= ~(1u << follow);
                r = follow;
            }
            else
            {
                available &= waiting ? available : available & (available - 1);
                deposited &= ~(1u << r);
            }
            ended[level] = UINT8_MAX;
            regs[interval] = r;
            last[input->values[interval]] = r;
            tier1_allocation_note_opening(input, last, interval, r);
            level += 1;
        }
    }
}

// The cross-product for small fixed sets, 16 intervals at a time. All borrowed tails are masked.
static void tier1_allocation_filter_fixed_simple(const Tier1AllocationInput* input, uint32_t* allowed)
{
    const Tier1AllocationInput columns = *input;
    for (uint32_t f = 0; f < columns.fixed.count; f += 1)
    {
        for (uint32_t first = 0; first < columns.count; first += 16)
        {
            const uint32_t remaining = columns.count - first;
            const uint32_t length = remaining < 16 ? remaining : 16;
            const __mmask16 lanes = (__mmask16)((1u << length) - 1);
            const __m512i start = _mm512_maskz_loadu_epi32(lanes, columns.starts + first);
            const __m512i end = _mm512_maskz_loadu_epi32(lanes, columns.ends + first);
            const __m128i classes = _mm_maskz_loadu_epi8(lanes, columns.classes + first);
            const __mmask16 same = _mm_cmpeq_epi8_mask(classes, _mm_set1_epi8((char)columns.fixed.classes[f]));
            const __mmask16 overlap = lanes & same & _mm512_cmplt_epu32_mask(start, _mm512_set1_epi32((int32_t)columns.fixed.ends[f])) & _mm512_cmpgt_epu32_mask(end, _mm512_set1_epi32((int32_t)columns.fixed.starts[f]));
            const __m512i current = _mm512_maskz_loadu_epi32(lanes, allowed + first);
            const __m512i trimmed = _mm512_andnot_si512(_mm512_set1_epi32((int32_t)columns.fixed.registers[f]), current);
            _mm512_mask_storeu_epi32(allowed + first, overlap, trimmed);
        }
    }
}

// Query intervals in end-event order. Before [start,end)'s query, incorporate exactly fixed.starts < end;
// register r overlaps iff its prefix maximum fixed end is > start. Ends at start and starts at end do not overlap.
// Reuse the dead event buckets as start-position lists. Work is O(positions + fixed + events), with 32 register
// lanes per class; scratch is one u32 per fixed range. Required-use/start events do not query or advance the sweep.
static bool tier1_allocation_filter_fixed(const Tier1AllocationInput* input, Arena* arena, const uint32_t* events, uint32_t event_count, uint32_t* buckets, uint32_t* allowed)
{
    const Tier1AllocationInput columns = *input;
    bool valid = true;
    if (columns.fixed.count != 0 && columns.count != 0)
    {
        // Avoid index overhead when the cross-product fits sixteen comparisons per input row plus the already-paid
        // position domain. This keeps tiny functions/small fixed sets simple while bounding that work linearly too.
        const uint64_t simple_budget = columns.position_count + 16ull * (columns.count + columns.fixed.count);
        const bool simple = (uint64_t)columns.fixed.count * columns.count <= simple_budget;
        if (simple)
        {
            tier1_allocation_filter_fixed_simple(input, allowed);
        }
        else
        {
            uint32_t* next = arena_push_array(arena, columns.fixed.count, sizeof(uint32_t), 4);
            valid = next != 0;
            if (valid)
            {
                uint32_t maximum_ends[BUSTER_TIER1_ALLOCATE_CLASSES][32] = { 0 };
                memset(buckets, 0, ((uint64_t)columns.position_count + 2) * sizeof(uint32_t));
                for (uint32_t f = 0; f < columns.fixed.count; f += 1)
                {
                    const uint32_t start = columns.fixed.starts[f];
                    next[f] = buckets[start];
                    buckets[start] = f + 1;
                }
                uint32_t position = 0;
                for (uint32_t e = 0; e < event_count; e += 1)
                {
                    if ((events[e] & (BUSTER_TIER1_ALLOCATE_USE_EVENT | 1)) == 0)
                    {
                        const uint32_t i = events[e] >> 1;
                        while (position < columns.ends[i])
                        {
                            for (uint32_t link = buckets[position]; link != 0; link = next[link - 1])
                            {
                                const uint32_t f = link - 1;
                                uint32_t* maximum = maximum_ends[columns.fixed.classes[f]];
                                const __m512i end = _mm512_set1_epi32((int32_t)columns.fixed.ends[f]);
                                for (uint32_t r = 0; r < 32; r += 16)
                                {
                                    const __m512i previous = _mm512_loadu_si512(maximum + r);
                                    const __m512i updated = _mm512_mask_max_epu32(previous, (__mmask16)(columns.fixed.registers[f] >> r), previous, end);
                                    _mm512_storeu_si512(maximum + r, updated);
                                }
                            }
                            position += 1;
                        }
                        const uint32_t* maximum = maximum_ends[columns.classes[i]];
                        const __m512i start = _mm512_set1_epi32((int32_t)columns.starts[i]);
                        const uint32_t low = _mm512_cmpgt_epu32_mask(_mm512_loadu_si512(maximum), start);
                        const uint32_t high = _mm512_cmpgt_epu32_mask(_mm512_loadu_si512(maximum + 16), start);
                        allowed[i] &= ~(low | (high << 16));
                    }
                }
            }
        }
    }
    return valid;
}

// The allocator, compiled twice (tier1_allocate_impl): `hinted`, a constant, says whether the input has hint_values.
// Without them the body has no hint code at all, so that an input without hints runs the code it ran before them.
// The production path colors regular classes; `color` is false only for the independent scan reference. The production
// class-event column is eight temporary bytes per interval.
static inline __attribute__((always_inline)) Tier1AllocationError tier1_allocate_body(const Tier1AllocationInput* input, Arena* arena, bool color, bool hinted, Tier1AllocationVerdict* verdict, Tier1Allocation* result)
{
    // A local copy keeps the column pointers in registers: under -fno-strict-aliasing each store below could change
    // *input, and clang would reload them after every one. Its address must not escape, or the stores could alias
    // it as well: the helpers take input and make their own copies.
    const Tier1AllocationInput columns = input != 0 ? *input : (Tier1AllocationInput){ 0 };
    Tier1AllocationError error = TIER1_ALLOCATION_INVALID;
    const uint64_t saved = arena != 0 ? arena->length : 0;
    Tier1Allocation allocation = { 0 };
    uint64_t retained = saved;
    uint32_t* events = 0;
    uint32_t* buckets = 0;
    uint32_t* allowed = 0;
    uint32_t* split = 0;
    uint32_t* class_events = 0;
    uint8_t* regs = 0;
    uint8_t* kinds = 0;
    uint8_t* value_seen = 0;
    uint32_t* value_active_end = 0;
    // With hint_values, each value's most recently assigned register.
    uint8_t* value_last = 0;
    uint32_t* use_intervals = 0;
    // With required uses, each value's uses over all its intervals: the scan's tie-break between equally distant ones.
    uint32_t* value_weights = 0;
    Tier1AllocationPieces pieces = { 0 };
    bool extended[BUSTER_TIER1_ALLOCATE_CLASSES] = { false };
    uint32_t event_count = 0;
    uint32_t fragment_capacity = 0;
    if (arena != 0 && result != 0 && tier1_allocation_input_valid(input))
    {
        error = TIER1_ALLOCATION_CAPACITY;
        fragment_capacity = columns.count * 2 + (columns.use_required != 0 ? columns.use_count * 2 : 0);
        event_count = columns.count * 2;
        if (columns.use_required != 0)
        {
            for (uint32_t use = 0; use < columns.use_count; use += 1)
            {
                event_count += columns.use_required[use];
            }
        }
        event_count += columns.clobber_count;
        allocation.interval_count = columns.count;
        allocation.fragment_offsets = arena_push_array(arena, (uint64_t)columns.count + 1, sizeof(uint32_t), 4);
        allocation.starts = arena_push_array(arena, fragment_capacity, sizeof(uint32_t), 4);
        allocation.ends = arena_push_array(arena, fragment_capacity, sizeof(uint32_t), 4);
        allocation.kinds = arena_push_array(arena, fragment_capacity, sizeof(uint8_t), 1);
        allocation.registers = arena_push_array(arena, fragment_capacity, sizeof(uint8_t), 1);
        allocation.value_registers = arena_push_array(arena, columns.value_count, sizeof(uint8_t), 1);
        allocation.spill_ids = arena_push_array(arena, columns.value_count, sizeof(uint32_t), 4);
        allocation.spill_values = arena_push_array(arena, columns.value_count, sizeof(uint32_t), 4);
        retained = arena->length;
        buckets = arena_push_array(arena, (uint64_t)columns.position_count + 2, sizeof(uint32_t), 4);
        events = arena_push_array(arena, event_count, sizeof(uint32_t), 4);
        allowed = arena_push_array(arena, columns.count, sizeof(uint32_t), 4);
        split = arena_push_array(arena, columns.count, sizeof(uint32_t), 4);
        regs = arena_push_array(arena, columns.count, sizeof(uint8_t), 1);
        kinds = arena_push_array(arena, columns.count, sizeof(uint8_t), 1);
        value_seen = arena_push_array(arena, columns.value_count, sizeof(uint8_t), 1);
        value_active_end = arena_push_array(arena, columns.value_count, sizeof(uint32_t), 4);
        if (allocation.fragment_offsets != 0 && allocation.starts != 0 && allocation.ends != 0 && allocation.kinds != 0 && allocation.registers != 0 && allocation.value_registers != 0 && allocation.spill_ids != 0 && allocation.spill_values != 0 && buckets != 0 && events != 0 && allowed != 0 && split != 0 && regs != 0 && kinds != 0 && value_seen != 0 && value_active_end != 0)
        {
            error = TIER1_ALLOCATION_OK;
        }
        if (error == TIER1_ALLOCATION_OK && hinted)
        {
            value_last = arena_push_array(arena, tier1_allocation_hint_bytes(&columns), sizeof(uint8_t), 1);
            if (value_last == 0)
            {
                error = TIER1_ALLOCATION_CAPACITY;
            }
        }
        if (error == TIER1_ALLOCATION_OK && color)
        {
            class_events = arena_push_array(arena, (uint64_t)columns.count * 2, sizeof(uint32_t), 4);
            if (class_events == 0)
            {
                error = TIER1_ALLOCATION_CAPACITY;
            }
        }
        if (error == TIER1_ALLOCATION_OK && columns.use_required != 0)
        {
            use_intervals = arena_push_array(arena, columns.use_count, sizeof(uint32_t), 4);
            value_weights = arena_push_array(arena, (uint64_t)columns.value_count + 1, sizeof(uint32_t), 4);
            pieces.pieces = arena_push_array(arena, fragment_capacity, sizeof(Tier1AllocationPiece), _Alignof(Tier1AllocationPiece));
            pieces.heads = arena_push_array(arena, columns.count, sizeof(uint32_t), 4);
            pieces.tails = arena_push_array(arena, columns.count, sizeof(uint32_t), 4);
            if (use_intervals == 0 || value_weights == 0 || pieces.pieces == 0 || pieces.heads == 0 || pieces.tails == 0)
            {
                error = TIER1_ALLOCATION_CAPACITY;
            }
        }
    }
    if (error == TIER1_ALLOCATION_OK)
    {
        memset(buckets, 0, ((uint64_t)columns.position_count + 2) * sizeof(uint32_t));
        if (value_weights != 0)
        {
            memset(value_weights, 0, ((uint64_t)columns.value_count + 1) * sizeof(uint32_t));
        }
        memset(value_seen, 0, columns.value_count);
        memset(value_active_end, 0, (uint64_t)columns.value_count * sizeof(uint32_t));
        memset(allocation.value_registers, UINT8_MAX, columns.value_count);
        memset(allocation.spill_ids, 0xff, (uint64_t)columns.value_count * sizeof(uint32_t));
        for (uint32_t k = 0; k < columns.clobber_count; k += 1)
        {
            buckets[columns.clobbers[k] + 1] += 1;
        }
        for (uint32_t i = 0; i < columns.count; i += 1)
        {
            buckets[columns.starts[i] + 1] += 1;
            buckets[columns.ends[i] + 1] += 1;
            allowed[i] = columns.allowed_registers[i];
            split[i] = columns.ends[i];
            regs[i] = UINT8_MAX;
            kinds[i] = BUSTER_TIER1_ALLOCATE_REGISTER;
            if (columns.use_required != 0)
            {
                pieces.heads[i] = UINT32_MAX;
                pieces.tails[i] = UINT32_MAX;
                value_weights[columns.values[i]] += columns.use_offsets[i + 1] - columns.use_offsets[i];
                for (uint32_t use = columns.use_offsets[i]; use < columns.use_offsets[i + 1]; use += 1)
                {
                    use_intervals[use] = i;
                    buckets[columns.use_positions[use] + 1] += columns.use_required[use];
                }
            }
        }
        for (uint32_t position = 1; position <= columns.position_count + 1; position += 1)
        {
            buckets[position] += buckets[position - 1];
        }
        // End events precede starts at the same position, so adjacent half-open intervals can reuse registers.
        for (uint32_t i = 0; i < columns.count; i += 1)
        {
            events[buckets[columns.ends[i]]] = i * 2;
            buckets[columns.ends[i]] += 1;
        }
        // Clobbers (#2574) follow the ends and precede the starts, so that an interval starting at one keeps its register.
        for (uint32_t k = 0; k < columns.clobber_count; k += 1)
        {
            events[buckets[columns.clobbers[k]]] = BUSTER_TIER1_ALLOCATE_USE_EVENT | (columns.use_count + k);
            buckets[columns.clobbers[k]] += 1;
        }
        for (uint32_t i = 0; i < columns.count; i += 1)
        {
            events[buckets[columns.starts[i]]] = i * 2 + 1;
            buckets[columns.starts[i]] += 1;
        }
        if (columns.use_required != 0)
        {
            for (uint32_t use = 0; use < columns.use_count; use += 1)
            {
                if (columns.use_required[use] != 0)
                {
                    events[buckets[columns.use_positions[use]]] = BUSTER_TIER1_ALLOCATE_USE_EVENT | use;
                    buckets[columns.use_positions[use]] += 1;
                }
            }
        }
        for (uint32_t e = 0; error == TIER1_ALLOCATION_OK && e < event_count; e += 1)
        {
            if ((events[e] & BUSTER_TIER1_ALLOCATE_USE_EVENT) == 0 && (events[e] & 1) != 0)
            {
                const uint32_t i = events[e] >> 1;
                const uint32_t value = columns.values[i];
                if (value_active_end[value] > columns.starts[i])
                {
                    error = TIER1_ALLOCATION_INVALID;
                }
                if (value_seen[value] != 0 && value_seen[value] != columns.classes[i] + 1)
                {
                    error = TIER1_ALLOCATION_INVALID;
                }
                value_seen[value] = columns.classes[i] + 1;
                value_active_end[value] = columns.ends[i];
            }
        }
        // A hinted value's registers are its class's: a value without intervals gives no hint.
        for (uint32_t i = 0; error == TIER1_ALLOCATION_OK && hinted && i < columns.count; i += 1)
        {
            const uint32_t hinted = columns.hint_values[i];
            if (hinted != UINT32_MAX && value_seen[hinted] != 0 && value_seen[hinted] != columns.classes[i] + 1)
            {
                error = TIER1_ALLOCATION_INVALID;
            }
        }
        if (hinted && value_last != 0)
        {
            memset(value_last, UINT8_MAX, tier1_allocation_hint_bytes(&columns));
        }
        if (error == TIER1_ALLOCATION_OK && columns.fixed.count != 0 && !tier1_allocation_filter_fixed(input, arena, events, event_count, buckets, allowed))
        {
            error = TIER1_ALLOCATION_CAPACITY;
        }
        // The classes that have intervals, in one pass: a class without them has nothing to color, and its passes over
        // the intervals and the events, and the scan the common path would have left it, are skipped, so that a
        // function's empty classes (the vector and opmask ones, for most) cost nothing past this pass.
        uint32_t present = 0;
        for (uint32_t i = 0; i < columns.count; i += 1)
        {
            present |= 1u << columns.classes[i];
        }
        // And the classes with a resting interval (#3824), which take the scan: this problem's, and the verdict's. Only a
        // crowded dispatch loop's problem has any.
        uint32_t resting = 0;
        uint32_t verdict_resting = 0;
        const uint8_t* verdict_rests = verdict != 0 ? verdict->resting : 0;
        for (uint32_t i = 0; columns.resting != 0 && i < columns.count; i += 1)
        {
            resting |= columns.resting[i] != 0 ? 1u << columns.classes[i] : 0;
        }
        for (uint32_t i = 0; verdict_rests != 0 && i < columns.count; i += 1)
        {
            verdict_resting |= verdict_rests[i] != 0 ? 1u << columns.classes[i] : 0;
        }
        // #2538: the other problem's verdict, over this assignment's events, before its own scans. A class the common path
        // would color under that problem (every interval free, its pressure within the registers) meets no constraint.
        // Otherwise the scan fails only where a required start or use finds every register its interval may take held by
        // intervals required there; an interval that may take every register of its class can't, while the class has at
        // least as many registers as the most required uses at one position, of which it is one. So only an interval
        // whose registers are fewer, a parameter's bound definition, can fail, before its end, and the scan's state at an
        // event depends on the events before it alone: the verdict is the scan's over the events at positions below the
        // last such end. Where the class has fewer registers than that most, the scan runs whole. Then every column the
        // scans write goes back to where the assignment's own scans expect it.
        if (error == TIER1_ALLOCATION_OK && verdict != 0)
        {
            const bool whole = columns.use_required == 0 || columns.flags != 0;
            Tier1AllocationInput other = columns;
            other.allowed_registers = verdict->allowed_registers;
            other.resting = verdict->resting;
            for (uint32_t c = 0; c < BUSTER_TIER1_ALLOCATE_CLASSES; c += 1)
            {
                other.registers[c] = verdict->registers[c];
            }
            verdict->taken = true;
            verdict->constraint = false;
            for (uint32_t class = 0; class < BUSTER_TIER1_ALLOCATE_CLASSES; class += 1)
            {
                const uint32_t registers = verdict->registers[class];
                bool regular = color && (((columns.scan_classes | verdict_resting) >> class) & 1) == 0;
                bool members = false;
                uint32_t bound_end = 0;
                for (uint32_t i = 0; ((present >> class) & 1) != 0 && i < columns.count; i += 1)
                {
                    if (columns.classes[i] == class)
                    {
                        const bool bound = verdict->allowed_registers[i] != registers;
                        members = true;
                        regular &= !bound;
                        bound_end = bound && columns.ends[i] > bound_end ? columns.ends[i] : bound_end;
                        allowed[i] = verdict->allowed_registers[i];
                    }
                }
                // The class's pressure, and its most required uses at one position: a position's uses are adjacent events.
                int32_t live = 0;
                uint32_t peak = 0;
                uint32_t most = 0;
                uint32_t here = 0;
                uint32_t at = UINT32_MAX;
                for (uint32_t e = 0; members && e < event_count; e += 1)
                {
                    const bool use_event = (events[e] & BUSTER_TIER1_ALLOCATE_USE_EVENT) != 0;
                    const uint32_t use = events[e] & ~BUSTER_TIER1_ALLOCATE_USE_EVENT;
                    // A clobber (#2574) is no use and changes no pressure.
                    const bool clobber_event = use_event && use >= columns.use_count;
                    const uint32_t interval = use_event ? (clobber_event ? 0 : use_intervals[use]) : events[e] >> 1;
                    if (clobber_event)
                    {
                    }
                    else if (columns.classes[interval] == class && use_event)
                    {
                        here = columns.use_positions[use] == at ? here + 1 : 1;
                        at = columns.use_positions[use];
                        most = here > most ? here : most;
                    }
                    else if (columns.classes[interval] == class)
                    {
                        live += (events[e] & 1) != 0 ? 1 : -1;
                        peak = (uint32_t)live > peak ? (uint32_t)live : peak;
                    }
                }
                regular &= peak <= (uint32_t)__builtin_popcount(registers);
                if (members && !regular)
                {
                    // The events at positions below the last bound end: after the fill, buckets[q] counts those at or below q.
                    const bool all = whole || most > (uint32_t)__builtin_popcount(registers);
                    const uint32_t prefix = all ? event_count : bound_end == 0 ? 0 : buckets[bound_end - 1];
                    const bool assigned = columns.use_required != 0 ? tier1_allocate_scan_uses(&other, class, events, prefix, use_intervals, allowed, value_weights, regs, split, kinds, &pieces, hinted ? value_last : 0) :
                                                                      tier1_allocate_scan(&other, class, events, prefix, allowed, regs, split, kinds, hinted ? value_last : 0);
                    verdict->constraint = verdict->constraint || !assigned;
                }
            }
            for (uint32_t i = 0; i < columns.count; i += 1)
            {
                allowed[i] = columns.allowed_registers[i];
                split[i] = columns.ends[i];
                regs[i] = UINT8_MAX;
                kinds[i] = BUSTER_TIER1_ALLOCATE_REGISTER;
                if (columns.use_required != 0)
                {
                    pieces.heads[i] = UINT32_MAX;
                    pieces.tails[i] = UINT32_MAX;
                }
            }
            pieces.count = 0;
            if (hinted && value_last != 0)
            {
                memset(value_last, UINT8_MAX, tier1_allocation_hint_bytes(&columns));
            }
        }
        for (uint32_t class = 0; error == TIER1_ALLOCATION_OK && class < BUSTER_TIER1_ALLOCATE_CLASSES; class += 1)
        {
            bool regular = color && (((columns.scan_classes | resting) >> class) & 1) == 0;
            uint32_t class_count = 0;
            uint32_t class_event_count = 0;
            int32_t live = 0;
            for (uint32_t i = 0; ((present >> class) & 1) != 0 && i < columns.count; i += 1)
            {
                if (columns.classes[i] == class)
                {
                    class_count += 1;
                    // An interval that avoids registers (#2767) is the scan's without hints: the rule alone takes each level's
                    // register, where the hinted copy swaps it for another free one as it does for a hint.
                    regular &= allowed[i] == columns.registers[class] && (hinted || columns.avoided_registers == 0 || (columns.avoided_registers[i] & allowed[i]) == 0);
                    // A recomputable interval a clobber reaches (#2574) leaves its register there, which only the scan does.
                    if (regular && columns.clobber_registers[class] != 0 && tier1_allocation_spill_kind(&columns, i) == BUSTER_TIER1_ALLOCATE_REMATERIALIZE)
                    {
                        regular = !tier1_allocation_clobbered(&columns, columns.starts[i], columns.ends[i]);
                    }
                }
            }
            for (uint32_t e = 0; class_count != 0 && e < event_count; e += 1)
            {
                const uint32_t interval = events[e] >> 1;
                if ((events[e] & BUSTER_TIER1_ALLOCATE_USE_EVENT) == 0 && columns.classes[interval] == class)
                {
                    const int32_t delta = (events[e] & 1) != 0 ? 1 : -1;
                    live += delta;
                    if ((uint32_t)live > allocation.peak_pressure[class])
                    {
                        allocation.peak_pressure[class] = (uint32_t)live;
                    }
                    if (color)
                    {
                        class_events[class_event_count] = events[e];
                    }
                    class_event_count += 1;
                }
            }
            regular &= allocation.peak_pressure[class] <= (uint32_t)__builtin_popcount(columns.registers[class]);
            if (regular && class_count != 0)
            {
                tier1_allocation_color(input, class, class_events, class_event_count, regs, hinted ? value_last : 0);
                allocation.vector_intervals += class_count;
            }
            else if (class_count != 0)
            {
                allocation.scalar_intervals += class_count;
                bool assigned = false;
                if (columns.use_required != 0)
                {
                    extended[class] = true;
                    assigned = tier1_allocate_scan_uses(input, class, events, event_count, use_intervals, allowed, value_weights, regs, split, kinds, &pieces, hinted ? value_last : 0);
                }
                else
                {
                    assigned = tier1_allocate_scan(input, class, events, event_count, allowed, regs, split, kinds, hinted ? value_last : 0);
                }
                if (!assigned)
                {
                    error = TIER1_ALLOCATION_CONSTRAINT;
                }
            }
        }
    }
    if (error == TIER1_ALLOCATION_OK)
    {
        memset(value_seen, 0, columns.value_count);
        for (uint32_t i = 0; i < columns.count; i += 1)
        {
            allocation.fragment_offsets[i] = allocation.fragment_count;
            const uint32_t value = columns.values[i];
            uint8_t direct = UINT8_MAX;
            if (extended[columns.classes[i]])
            {
                uint32_t piece_count = 0;
                for (uint32_t id = pieces.heads[i]; id != UINT32_MAX; id = pieces.pieces[id].next)
                {
                    const Tier1AllocationPiece piece = pieces.pieces[id];
                    const uint32_t fragment = allocation.fragment_count;
                    allocation.fragment_count += 1;
                    allocation.starts[fragment] = piece.start;
                    allocation.ends[fragment] = piece.end;
                    allocation.kinds[fragment] = piece.kind;
                    allocation.registers[fragment] = piece.reg;
                    if (piece.kind == BUSTER_TIER1_ALLOCATE_SPILL && allocation.spill_ids[value] == UINT32_MAX)
                    {
                        allocation.spill_ids[value] = allocation.spill_count;
                        allocation.spill_values[allocation.spill_count] = value;
                        allocation.spill_count += 1;
                    }
                    piece_count += 1;
                    direct = piece.kind == BUSTER_TIER1_ALLOCATE_REGISTER && piece_count == 1 ? piece.reg : UINT8_MAX;
                }
                allocation.splits += piece_count - 1;
            }
            else if (split[i] > columns.starts[i])
            {
                const uint32_t fragment = allocation.fragment_count;
                allocation.fragment_count += 1;
                allocation.starts[fragment] = columns.starts[i];
                allocation.ends[fragment] = split[i];
                allocation.kinds[fragment] = BUSTER_TIER1_ALLOCATE_REGISTER;
                allocation.registers[fragment] = regs[i];
            }
            if (!extended[columns.classes[i]] && split[i] < columns.ends[i])
            {
                const uint32_t fragment = allocation.fragment_count;
                allocation.fragment_count += 1;
                allocation.starts[fragment] = split[i];
                allocation.ends[fragment] = columns.ends[i];
                allocation.kinds[fragment] = kinds[i];
                allocation.registers[fragment] = UINT8_MAX;
                allocation.splits += split[i] > columns.starts[i] ? 1 : 0;
                if (kinds[i] == BUSTER_TIER1_ALLOCATE_SPILL && allocation.spill_ids[value] == UINT32_MAX)
                {
                    allocation.spill_ids[value] = allocation.spill_count;
                    allocation.spill_values[allocation.spill_count] = value;
                    allocation.spill_count += 1;
                }
            }
            if (!extended[columns.classes[i]])
            {
                direct = split[i] == columns.ends[i] ? regs[i] : UINT8_MAX;
            }
            if (value_seen[value] == 0)
            {
                allocation.value_registers[value] = direct;
                value_seen[value] = 1;
            }
            else if (allocation.value_registers[value] != direct)
            {
                allocation.value_registers[value] = UINT8_MAX;
            }
        }
        allocation.fragment_offsets[columns.count] = allocation.fragment_count;
        allocation.retained_bytes = retained - saved;
        allocation.scratch_bytes = arena->length - retained;
        arena_pop_to(arena, retained);
        *result = allocation;
    }
    else if (arena != 0)
    {
        arena_pop_to(arena, saved);
    }
    return error;
}

// Each hint a value of the input's, and each hinted interval one of its class that starts before it; one named by its
// exit (BUSTER_TIER1_ALLOCATE_HINT_EXIT) ends at or before it starts.
static bool tier1_allocation_hints_valid(const Tier1AllocationInput* input)
{
    bool valid = true;
    for (uint32_t i = 0; valid && i < input->count && input->count <= BUSTER_TIER1_ALLOCATE_MAX_INTERVALS; i += 1)
    {
        valid = input->hint_values[i] == UINT32_MAX || input->hint_values[i] < input->value_count;
        valid = valid && (input->register_hints == 0 || input->register_hints[i] == UINT8_MAX || input->register_hints[i] < 32);
        const uint32_t alternate = input->alternate_intervals != 0 ? input->alternate_intervals[i] : UINT32_MAX;
        valid = valid && (alternate == UINT32_MAX || (input->hint_intervals != 0 && alternate < input->count && input->classes != 0 && input->starts != 0 &&
                                                      input->classes[alternate] == input->classes[i] && input->starts[alternate] < input->starts[i]));
        const uint32_t named = input->hint_intervals != 0 ? input->hint_intervals[i] : UINT32_MAX;
        const bool exit = named != UINT32_MAX && (named & BUSTER_TIER1_ALLOCATE_HINT_EXIT) != 0;
        const uint32_t earlier = named & ~BUSTER_TIER1_ALLOCATE_HINT_EXIT;
        valid = valid && (named == UINT32_MAX || (earlier < input->count && input->classes != 0 && input->starts != 0 && input->classes[earlier] == input->classes[i] && input->starts[earlier] < input->starts[i] &&
                                                  (!exit || (input->ends != 0 && input->ends[earlier] <= input->starts[i]))));
        const uint32_t continued = input->continuation_intervals != 0 ? input->continuation_intervals[i] : UINT32_MAX;
        valid = valid && (continued == UINT32_MAX || (input->hint_intervals != 0 && continued < input->count && input->values != 0 && input->starts != 0 && input->values[continued] == input->values[i] &&
                                                      input->starts[continued] <= input->starts[i]));
    }
    return valid;
}

// The hinted copy: valid hints, then the body with its hint code, and with `verdict` another problem's.
static __attribute__((noinline)) Tier1AllocationError tier1_allocate_hinted(const Tier1AllocationInput* input, Arena* arena, Tier1AllocationVerdict* verdict, Tier1Allocation* result)
{
    return tier1_allocation_hints_valid(input) ? tier1_allocate_body(input, arena, true, true, verdict, result) : TIER1_ALLOCATION_INVALID;
}

static Tier1AllocationError tier1_allocate_impl(const Tier1AllocationInput* input, Arena* arena, Tier1Allocation* result)
{
    return input != 0 && input->hint_values != 0 ? tier1_allocate_hinted(input, arena, 0, result) : tier1_allocate_body(input, arena, true, false, 0, result);
}

// #2538: tier1_allocate, and another problem's verdict over the same intervals
// (Tier1AllocationVerdict), whose scans share this call's validation and sorted events. Only a hinted input without
// fixed ranges, as tier1_cfg's are, takes one; `verdict->taken` says so.
static __attribute__((unused)) Tier1AllocationError tier1_allocate_verdict(const Tier1AllocationInput* input, Arena* arena, Tier1AllocationVerdict* verdict, Tier1Allocation* result)
{
    const bool hinted = input != 0 && input->hint_values != 0 && input->fixed.count == 0;
    verdict->taken = false;
    verdict->constraint = false;
    return hinted ? tier1_allocate_hinted(input, arena, verdict, result) : tier1_allocate_impl(input, arena, result);
}

static __attribute__((unused)) Tier1AllocationError tier1_allocate(const Tier1AllocationInput* input, Arena* arena, Tier1Allocation* result)
{
    return tier1_allocate_impl(input, arena, result);
}

// The former scan policy, independent of regular-class coloring: every class takes the constrained scan. Tests retain it
// as a validity oracle, not as a production host policy (#1395).
static __attribute__((unused)) Tier1AllocationError tier1_allocate_scan_reference(const Tier1AllocationInput* input, Arena* arena, Tier1Allocation* result)
{
    Tier1AllocationError error = TIER1_ALLOCATION_INVALID;
    if (input != 0 && input->hint_values != 0)
    {
        error = tier1_allocation_hints_valid(input) ? tier1_allocate_body(input, arena, false, true, 0, result) : TIER1_ALLOCATION_INVALID;
    }
    else
    {
        error = tier1_allocate_body(input, arena, false, false, 0, result);
    }
    return error;
}

static __attribute__((unused)) bool tier1_allocation_location(const Tier1AllocationInput* input, const Tier1Allocation* allocation, uint32_t interval, uint32_t position, Tier1AllocationLocation* result)
{
    bool found = false;
    if (interval < input->count && interval < allocation->interval_count)
    {
        for (uint32_t f = allocation->fragment_offsets[interval]; f < allocation->fragment_offsets[interval + 1]; f += 1)
        {
            if (position >= allocation->starts[f] && position < allocation->ends[f])
            {
                *result = (Tier1AllocationLocation){
                    .spill_id = allocation->spill_ids[input->values[interval]],
                    .kind = allocation->kinds[f],
                    .reg = allocation->registers[f],
                };
                found = true;
            }
        }
    }
    return found;
}

// Deliberately independent O(fragments^2) validity oracle for tests and qualification, not the production hot path.
static __attribute__((unused)) bool tier1_allocation_verify(const Tier1AllocationInput* input, const Tier1Allocation* allocation)
{
    bool valid = tier1_allocation_input_valid(input) && allocation != 0;
    if (valid)
    {
        valid = allocation->interval_count == input->count && allocation->fragment_count <= input->count * 2 + input->use_count * 2 && allocation->spill_count <= input->value_count;
        valid = valid && allocation->fragment_offsets != 0 && allocation->fragment_offsets[0] == 0 && allocation->fragment_offsets[input->count] == allocation->fragment_count;
        valid = valid && (allocation->fragment_count == 0 || (allocation->starts != 0 && allocation->ends != 0 && allocation->kinds != 0 && allocation->registers != 0));
        valid = valid && (input->value_count == 0 || (allocation->spill_ids != 0 && allocation->spill_values != 0 && allocation->value_registers != 0));
    }
    for (uint32_t i = 0; valid && i < input->count; i += 1)
    {
        const uint32_t first = allocation->fragment_offsets[i];
        const uint32_t end = allocation->fragment_offsets[i + 1];
        valid = first < end && end <= allocation->fragment_count;
        uint32_t cursor = input->starts[i];
        for (uint32_t f = first; valid && f < end; f += 1)
        {
            const uint8_t kind = allocation->kinds[f];
            valid = allocation->starts[f] == cursor && allocation->starts[f] < allocation->ends[f] && allocation->ends[f] <= input->ends[i] && kind <= BUSTER_TIER1_ALLOCATE_REMATERIALIZE;
            cursor = allocation->ends[f];
            const uint8_t direct = allocation->value_registers[input->values[i]];
            valid = valid && (direct == UINT8_MAX || (kind == BUSTER_TIER1_ALLOCATE_REGISTER && direct == allocation->registers[f]));
            if (valid && kind == BUSTER_TIER1_ALLOCATE_REGISTER)
            {
                const uint32_t reg = allocation->registers[f];
                valid = reg < 32 && ((input->allowed_registers[i] >> reg) & 1) != 0;
                for (uint32_t fixed = 0; valid && fixed < input->fixed.count; fixed += 1)
                {
                    valid = input->classes[i] != input->fixed.classes[fixed] || allocation->starts[f] >= input->fixed.ends[fixed] || allocation->ends[f] <= input->fixed.starts[fixed] || ((input->fixed.registers[fixed] >> reg) & 1) == 0;
                }
                for (uint32_t other = 0; valid && other < i; other += 1)
                {
                    for (uint32_t g = allocation->fragment_offsets[other]; valid && g < allocation->fragment_offsets[other + 1]; g += 1)
                    {
                        const bool overlap = allocation->starts[f] < allocation->ends[g] && allocation->ends[f] > allocation->starts[g];
                        valid = !overlap || (input->values[i] != input->values[other] && (input->classes[i] != input->classes[other] || allocation->kinds[g] != BUSTER_TIER1_ALLOCATE_REGISTER || reg != allocation->registers[g]));
                    }
                }
            }
            else if (valid)
            {
                valid = allocation->registers[f] == UINT8_MAX && (input->flags == 0 || (input->flags[i] & BUSTER_TIER1_ALLOCATE_REQUIRED) == 0);
                if (kind == BUSTER_TIER1_ALLOCATE_SPILL)
                {
                    const uint32_t slot = allocation->spill_ids[input->values[i]];
                    valid = valid && slot < allocation->spill_count && allocation->spill_values[slot] == input->values[i];
                }
                else
                {
                    valid = valid && input->rematerializable != 0 && input->rematerializable[i] != 0;
                }
            }
        }
        valid = valid && cursor == input->ends[i];
        if (input->use_required != 0)
        {
            for (uint32_t use = input->use_offsets[i]; valid && use < input->use_offsets[i + 1]; use += 1)
            {
                if (input->use_required[use] != 0)
                {
                    Tier1AllocationLocation location = { 0 };
                    valid = tier1_allocation_location(input, allocation, i, input->use_positions[use], &location) && location.kind == BUSTER_TIER1_ALLOCATE_REGISTER;
                }
            }
        }
    }
    for (uint32_t s = 0; valid && s < allocation->spill_count; s += 1)
    {
        const uint32_t value = allocation->spill_values[s];
        valid = value < input->value_count && allocation->spill_ids[value] == s;
    }
    for (uint32_t value = 0; valid && value < input->value_count; value += 1)
    {
        const uint32_t slot = allocation->spill_ids[value];
        valid = slot == UINT32_MAX || (slot < allocation->spill_count && allocation->spill_values[slot] == value);
    }
    return valid;
}

// Location ids are opaque to this routine: registers and stack slots can occupy separate caller-defined ranges.
// Moves are same-width, same-class, non-aliasing location assignments; each destination is unique. The scratch id
// must not occur in the input. A caller that cannot emit memory-to-memory moves reserves another machine scratch.
typedef struct Tier1ParallelMoves Tier1ParallelMoves;
struct Tier1ParallelMoves
{
    const uint32_t* sources;
    const uint32_t* destinations;
    uint32_t count;
    uint32_t scratch;
};

typedef struct Tier1ResolvedMoves Tier1ResolvedMoves;
struct Tier1ResolvedMoves
{
    uint32_t* sources;
    uint32_t* destinations;
    uint32_t count;
};

// The most moves the register form resolves (tier1_resolve_moves_register): one lane each of two 16-lane registers.
// Every set of sqlite3.c's, Lua's and musl's --tier1 compiles has at most 12 (#3450's census).
#define BUSTER_TIER1_MOVE_REGISTER_COUNT 32

// The checks both forms share before any storage: the columns, the count and the output's room.
static bool tier1_resolve_moves_accepts(const Tier1ParallelMoves* input, const Arena* arena, const Tier1ResolvedMoves* result)
{
    return input != 0 && arena != 0 && result != 0 && input->count <= BUSTER_TIER1_ALLOCATE_MAX_INPUTS &&
        (input->count == 0 || (input->sources != 0 && input->destinations != 0));
}

// The 32-bit mask of a comparison over two 16-lane halves.
static uint32_t tier1_move_mask(__mmask16 low, __mmask16 high)
{
    return (uint32_t)low | (uint32_t)high << 16;
}

// Up to 32 moves in two registers each of sources and destinations. A destination's readers are a 32-bit row (the
// moves whose source it is), the 32 rows in two registers of dwords; each step tests every row against the pending
// mask at once and takes the lowest ready move, or saves the lowest pending destination when none is ready. Nothing
// but the output is pushed.
static Tier1AllocationError tier1_resolve_moves_register(const Tier1ParallelMoves* input, Arena* arena, Tier1ResolvedMoves* result)
{
    const uint64_t saved = arena->length;
    const uint32_t count = input->count;
    const uint32_t live = (uint32_t)((UINT64_C(1) << count) - 1);
    const __mmask16 live_low = (__mmask16)live;
    const __mmask16 live_high = (__mmask16)(live >> 16);
    const __m512i sources_low = _mm512_maskz_loadu_epi32(live_low, input->sources);
    // The upper half's address only where it has a lane: past a shorter column, or from a null one, none is formed.
    const uint32_t* const sources_upper = live_high != 0 ? input->sources + 16 : input->sources;
    const uint32_t* const destinations_upper = live_high != 0 ? input->destinations + 16 : input->destinations;
    const __m512i sources_high = _mm512_maskz_loadu_epi32(live_high, sources_upper);
    const __m512i destinations_low = _mm512_maskz_loadu_epi32(live_low, input->destinations);
    const __m512i destinations_high = _mm512_maskz_loadu_epi32(live_high, destinations_upper);
    const __m512i scratch = _mm512_set1_epi32((int)input->scratch);
    uint32_t invalid = tier1_move_mask(_mm512_cmpeq_epi32_mask(sources_low, scratch) | _mm512_cmpeq_epi32_mask(destinations_low, scratch),
        _mm512_cmpeq_epi32_mask(sources_high, scratch) | _mm512_cmpeq_epi32_mask(destinations_high, scratch)) & live;
    uint32_t pending = tier1_move_mask(_mm512_cmpneq_epi32_mask(sources_low, destinations_low), _mm512_cmpneq_epi32_mask(sources_high, destinations_high)) & live;
    uint32_t rows[32] __attribute__((aligned(64))) = { 0 };
    uint32_t source[32];
    uint32_t destination[32];
    _mm512_storeu_si512(source, sources_low);
    _mm512_storeu_si512(source + 16, sources_high);
    _mm512_storeu_si512(destination, destinations_low);
    _mm512_storeu_si512(destination + 16, destinations_high);
    for (uint32_t j = 0; j < count; j += 1)
    {
        const __m512i written = _mm512_set1_epi32((int)destination[j]);
        // A second move to the same destination is invalid; a move reading it is one of its row.
        invalid |= tier1_move_mask(_mm512_cmpeq_epi32_mask(destinations_low, written), _mm512_cmpeq_epi32_mask(destinations_high, written)) & live & ~(UINT32_C(1) << j);
        rows[j] = tier1_move_mask(_mm512_cmpeq_epi32_mask(sources_low, written), _mm512_cmpeq_epi32_mask(sources_high, written));
    }
    Tier1AllocationError error = invalid != 0 ? TIER1_ALLOCATION_INVALID : TIER1_ALLOCATION_OK;
    Tier1ResolvedMoves output = { 0 };
    if (error == TIER1_ALLOCATION_OK)
    {
        output.sources = arena_push_array(arena, (uint64_t)count * 2, sizeof(uint32_t), 4);
        output.destinations = arena_push_array(arena, (uint64_t)count * 2, sizeof(uint32_t), 4);
        error = output.sources == 0 || output.destinations == 0 ? TIER1_ALLOCATION_CAPACITY : TIER1_ALLOCATION_OK;
    }
    if (error == TIER1_ALLOCATION_OK)
    {
        __m512i readers_low = _mm512_load_si512(rows);
        __m512i readers_high = _mm512_load_si512(rows + 16);
        while (pending != 0)
        {
            // A row with a pending reader is a destination still read; the lowest pending move outside them is ready.
            const __m512i reading = _mm512_set1_epi32((int)pending);
            const uint32_t read = tier1_move_mask(_mm512_test_epi32_mask(readers_low, reading), _mm512_test_epi32_mask(readers_high, reading));
            const uint32_t ready = pending & ~read;
            if (ready != 0)
            {
                const uint32_t chosen = (uint32_t)__builtin_ctz(ready);
                output.sources[output.count] = source[chosen];
                output.destinations[output.count] = destination[chosen];
                pending &= ~(UINT32_C(1) << chosen);
            }
            else
            {
                // Every pending destination is read: disjoint cycles. Its readers read scratch from now on, which no
                // destination is, so the saved destination's row empties.
                const uint32_t first = (uint32_t)__builtin_ctz(pending);
                output.sources[output.count] = destination[first];
                output.destinations[output.count] = input->scratch;
                uint32_t moved = rows[first] & pending;
                while (moved != 0)
                {
                    source[__builtin_ctz(moved)] = input->scratch;
                    moved &= moved - 1;
                }
                const uint32_t emptied = UINT32_C(1) << first;
                readers_low = _mm512_mask_mov_epi32(readers_low, (__mmask16)emptied, _mm512_setzero_si512());
                readers_high = _mm512_mask_mov_epi32(readers_high, (__mmask16)(emptied >> 16), _mm512_setzero_si512());
            }
            output.count += 1;
        }
        *result = output;
    }
    else
    {
        arena_pop_to(arena, saved);
    }
    return error;
}

// One stable radix pass of 8-bit digits over the keys' high halves, digit `shift` (32 to 56): conflict masks rank each
// lane within its bucket, so only a bucket's last lane in a block moves its cursor, and stores use scalar addresses,
// never Zen 5's slow scatter. Returns nothing; the caller swaps the buffers.
static void tier1_move_radix_pass(const uint64_t* input, uint64_t* output, uint32_t count, uint32_t shift)
{
    uint32_t histogram[256] = { 0 };
    for (uint32_t phase = 0; phase < 2; phase += 1)
    {
        if (phase == 1)
        {
            uint32_t total = 0;
            for (uint32_t bucket = 0; bucket < 256; bucket += 16)
            {
                // A 16-bucket inclusive scan, then the running total.
                __m512i counts = _mm512_loadu_si512(histogram + bucket);
                counts = _mm512_add_epi32(counts, _mm512_maskz_permutexvar_epi32(0xfffe, _mm512_setr_epi32(0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14), counts));
                counts = _mm512_add_epi32(counts, _mm512_maskz_permutexvar_epi32(0xfffc, _mm512_setr_epi32(0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13), counts));
                counts = _mm512_add_epi32(counts, _mm512_maskz_permutexvar_epi32(0xfff0, _mm512_setr_epi32(0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11), counts));
                counts = _mm512_add_epi32(counts, _mm512_maskz_permutexvar_epi32(0xff00, _mm512_setr_epi32(0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7), counts));
                const __m512i exclusive = _mm512_sub_epi32(counts, _mm512_loadu_si512(histogram + bucket));
                _mm512_storeu_si512(histogram + bucket, _mm512_add_epi32(exclusive, _mm512_set1_epi32((int)total)));
                total += (uint32_t)_mm512_reduce_add_epi32(_mm512_sub_epi32(counts, exclusive));
            }
        }
        for (uint32_t begin = 0; begin < count; begin += 16)
        {
            const uint32_t lanes = count - begin < 16 ? count - begin : 16;
            const uint32_t first = lanes < 8 ? lanes : 8;
            const uint32_t second = lanes > 8 ? lanes - 8 : 0;
            const __mmask16 mask = (__mmask16)((1u << lanes) - 1);
            const __m512i low = _mm512_maskz_loadu_epi64((__mmask8)((1u << first) - 1), input + begin);
            const __m512i high = _mm512_maskz_loadu_epi64((__mmask8)((1u << second) - 1), input + begin + first);
            const __m512i amount = _mm512_set1_epi64(shift);
            const __m256i a = _mm512_cvtepi64_epi32(_mm512_srlv_epi64(low, amount));
            const __m256i b = _mm512_cvtepi64_epi32(_mm512_srlv_epi64(high, amount));
            const __m512i digits = _mm512_and_si512(_mm512_inserti64x4(_mm512_castsi256_si512(a), b, 1), _mm512_set1_epi32(255));
            const __m512i conflicts = _mm512_maskz_conflict_epi32(mask, digits);
            const __m512i ranks = _mm512_popcnt_epi32(conflicts);
            const uint32_t earlier = (uint32_t)_mm512_reduce_or_epi32(conflicts);
            uint32_t buckets[16];
            uint32_t offsets[16];
            _mm512_storeu_si512(buckets, digits);
            _mm512_storeu_si512(offsets, ranks);
            if (phase == 1)
            {
                for (uint32_t lane = 0; lane < lanes; lane += 1)
                {
                    output[histogram[buckets[lane]] + offsets[lane]] = input[begin + lane];
                }
            }
            uint32_t last = (uint32_t)mask & ~earlier;
            while (last != 0)
            {
                const uint32_t lane = (uint32_t)__builtin_ctz(last);
                histogram[buckets[lane]] += offsets[lane] + 1;
                last &= last - 1;
            }
        }
    }
}

// The ready moves as a three-level bitset: a word of level 1 has a bit for each nonzero word of level 0, and level 2
// for level 1's. The lowest ready move is three tzcnts below the first nonzero top word, at most four for 2^20 moves.
typedef struct Tier1MoveReady Tier1MoveReady;
struct Tier1MoveReady
{
    uint64_t* level[3];
    uint32_t words[3];
};

static void tier1_move_ready_set(Tier1MoveReady* ready, uint32_t move)
{
    ready->level[0][move >> 6] |= UINT64_C(1) << (move & 63);
    ready->level[1][move >> 12] |= UINT64_C(1) << ((move >> 6) & 63);
    ready->level[2][move >> 18] |= UINT64_C(1) << ((move >> 12) & 63);
}

// Takes the lowest ready move off; UINT32_MAX when none is ready.
static uint32_t tier1_move_ready_take(Tier1MoveReady* ready)
{
    uint32_t top = 0;
    while (top < ready->words[2] && ready->level[2][top] == 0)
    {
        top += 1;
    }
    uint32_t move = UINT32_MAX;
    if (top < ready->words[2])
    {
        const uint32_t middle = top * 64 + (uint32_t)__builtin_ctzll(ready->level[2][top]);
        const uint32_t word = middle * 64 + (uint32_t)__builtin_ctzll(ready->level[1][middle]);
        move = word * 64 + (uint32_t)__builtin_ctzll(ready->level[0][word]);
        ready->level[0][word] &= ready->level[0][word] - 1;
        const uint64_t emptied1 = ready->level[0][word] == 0 ? UINT64_C(1) << (word & 63) : 0;
        ready->level[1][middle] &= ~emptied1;
        const uint64_t emptied2 = ready->level[1][middle] == 0 ? UINT64_C(1) << (middle & 63) : 0;
        ready->level[2][top] &= ~emptied2;
    }
    return move;
}

// More than 32 moves, up to 2^20. Masked 16-lane steps validate and pack (destination, identity bit 31 | input index)
// keys, which a vector radix sort orders by destination (only the digits that differ). Adjacent equal destinations
// are invalid. Each pending move's writer, the move whose destination is its source, is a 16-lane branchless binary
// search of the sorted destinations by gathers; its writer's reader count takes it by conflict masks. The ready moves
// are a bitset (Tier1MoveReady), and the cycle cursor steps 16 moves at a time. The emission itself is the ordered
// part: each choice depends on the one before (docs/tier1-allocation.md).
static Tier1AllocationError tier1_resolve_moves_wide(const Tier1ParallelMoves* input, Arena* arena, Tier1ResolvedMoves* result)
{
    const uint64_t saved = arena->length;
    const uint32_t count = input->count;
    Tier1ResolvedMoves output = { 0 };
    output.sources = arena_push_array(arena, (uint64_t)count * 2, sizeof(uint32_t), 4);
    output.destinations = arena_push_array(arena, (uint64_t)count * 2, sizeof(uint32_t), 4);
    const uint64_t retained = arena->length;
    const uint32_t words0 = (count + 63) / 64;
    const uint32_t words1 = (words0 + 63) / 64;
    const uint32_t words2 = (words1 + 63) / 64;
    uint64_t* keys = arena_push_array(arena, count, sizeof(uint64_t), 8);
    uint64_t* temporary = arena_push_array(arena, count, sizeof(uint64_t), 8);
    uint32_t* writers = arena_push_array(arena, count, sizeof(uint32_t), 4);
    uint32_t* uses = arena_push_array(arena, count, sizeof(uint32_t), 4);
    uint64_t* bits = arena_push_array(arena, (uint64_t)words0 + words1 + words2, sizeof(uint64_t), 8);
    Tier1AllocationError error = output.sources == 0 || output.destinations == 0 || keys == 0 || temporary == 0 || writers == 0 || uses == 0 || bits == 0 ?
        TIER1_ALLOCATION_CAPACITY : TIER1_ALLOCATION_OK;
    uint32_t varying = 0;
    if (error == TIER1_ALLOCATION_OK)
    {
        const __m512i scratch = _mm512_set1_epi32((int)input->scratch);
        const __m512i lane = _mm512_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
        const __m512i first = _mm512_set1_epi32((int)input->destinations[0]);
        __m512i differ = _mm512_setzero_si512();
        __mmask16 invalid = 0;
        for (uint32_t i = 0; i < count; i += 16)
        {
            const uint32_t left = count - i;
            const __mmask16 mask = left >= 16 ? 0xffff : (__mmask16)((1u << left) - 1);
            const __m512i sources = _mm512_maskz_loadu_epi32(mask, input->sources + i);
            const __m512i destinations = _mm512_maskz_loadu_epi32(mask, input->destinations + i);
            invalid |= (__mmask16)((_mm512_cmpeq_epi32_mask(sources, scratch) | _mm512_cmpeq_epi32_mask(destinations, scratch)) & mask);
            const __mmask16 identity = _mm512_mask_cmpeq_epi32_mask(mask, sources, destinations);
            differ = _mm512_or_si512(differ, _mm512_maskz_xor_epi32(mask, destinations, first));
            // An identity move's reader count is UINT32_MAX: it is never pending.
            _mm512_mask_storeu_epi32(uses + i, mask, _mm512_maskz_set1_epi32(identity, -1));
            const __m512i places = _mm512_mask_or_epi32(_mm512_add_epi32(lane, _mm512_set1_epi32((int)i)), identity, _mm512_add_epi32(lane, _mm512_set1_epi32((int)i)), _mm512_set1_epi32(INT32_MIN));
            const __m512i low = _mm512_unpacklo_epi32(places, destinations);
            const __m512i high = _mm512_unpackhi_epi32(places, destinations);
            // unpack interleaves within 128-bit lanes; put the eight keys of each half back in input order.
            const __m512i ordered_low = _mm512_permutex2var_epi64(low, _mm512_setr_epi64(0, 1, 8, 9, 2, 3, 10, 11), high);
            const __m512i ordered_high = _mm512_permutex2var_epi64(low, _mm512_setr_epi64(4, 5, 12, 13, 6, 7, 14, 15), high);
            _mm512_mask_storeu_epi64(keys + i, (__mmask8)mask, ordered_low);
            _mm512_mask_storeu_epi64(keys + i + 8, (__mmask8)(mask >> 8), ordered_high);
        }
        varying = (uint32_t)_mm512_reduce_or_epi32(differ);
        error = invalid != 0 ? TIER1_ALLOCATION_INVALID : TIER1_ALLOCATION_OK;
    }
    if (error == TIER1_ALLOCATION_OK)
    {
        for (uint32_t pass = 0; pass < 4; pass += 1)
        {
            if (((varying >> (pass * 8)) & 255) != 0)
            {
                tier1_move_radix_pass(keys, temporary, count, 32 + pass * 8);
                uint64_t* swap = keys;
                keys = temporary;
                temporary = swap;
            }
        }
        // Adjacent equal destinations.
        __mmask8 duplicate = 0;
        for (uint32_t i = 0; i + 1 < count; i += 8)
        {
            const uint32_t pairs = count - 1 - i < 8 ? count - 1 - i : 8;
            const __mmask8 mask = (__mmask8)((1u << pairs) - 1);
            const __m512i left = _mm512_srli_epi64(_mm512_maskz_loadu_epi64(mask, keys + i), 32);
            const __m512i right = _mm512_srli_epi64(_mm512_maskz_loadu_epi64(mask, keys + i + 1), 32);
            duplicate |= _mm512_mask_cmpeq_epi64_mask(mask, left, right);
        }
        error = duplicate != 0 ? TIER1_ALLOCATION_INVALID : TIER1_ALLOCATION_OK;
    }
    if (error == TIER1_ALLOCATION_OK)
    {
        // Each pending move's writer by a lower bound over the sorted destinations, the keys' high dwords.
        const int* const halves = (const int*)keys;
        uint32_t steps[24];
        uint32_t step_count = 0;
        for (uint32_t length = count; length > 1; length -= length / 2)
        {
            steps[step_count++] = length / 2;
        }
        const __m512i last = _mm512_set1_epi32((int)count - 1);
        for (uint32_t i = 0; i < count; i += 16)
        {
            const uint32_t left = count - i;
            const __mmask16 mask = left >= 16 ? 0xffff : (__mmask16)((1u << left) - 1);
            const __m512i sources = _mm512_maskz_loadu_epi32(mask, input->sources + i);
            const __mmask16 pending = _mm512_mask_cmpneq_epi32_mask(mask, _mm512_maskz_loadu_epi32(mask, uses + i), _mm512_set1_epi32(-1));
            __m512i base = _mm512_setzero_si512();
            for (uint32_t s = 0; s < step_count; s += 1)
            {
                const __m512i probe = _mm512_add_epi32(base, _mm512_set1_epi32((int)steps[s]));
                const __m512i value = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), pending, _mm512_add_epi32(_mm512_add_epi32(probe, probe), _mm512_set1_epi32(1)), halves, 4);
                base = _mm512_mask_add_epi32(base, _mm512_cmplt_epu32_mask(value, sources), base, _mm512_set1_epi32((int)steps[s]));
            }
            const __m512i value = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), pending, _mm512_add_epi32(_mm512_add_epi32(base, base), _mm512_set1_epi32(1)), halves, 4);
            base = _mm512_min_epu32(_mm512_mask_add_epi32(base, _mm512_cmplt_epu32_mask(value, sources), base, _mm512_set1_epi32(1)), last);
            const __m512i found = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), pending, _mm512_add_epi32(base, base), halves, 4);
            const __m512i at = _mm512_mask_i32gather_epi32(_mm512_setzero_si512(), pending, _mm512_add_epi32(_mm512_add_epi32(base, base), _mm512_set1_epi32(1)), halves, 4);
            // A writer is a pending move (its key's bit 31 clear) whose destination is the source.
            const __mmask16 owned = _mm512_mask_cmpeq_epi32_mask(pending, at, sources) & ~_mm512_movepi32_mask(found);
            _mm512_mask_storeu_epi32(writers + i, mask, _mm512_mask_mov_epi32(_mm512_set1_epi32(-1), owned, found));
        }
        // Reader counts: a block's lanes naming one writer add together, through the last of them.
        for (uint32_t i = 0; i < count; i += 16)
        {
            const uint32_t left = count - i;
            const __mmask16 mask = left >= 16 ? 0xffff : (__mmask16)((1u << left) - 1);
            const __m512i writer = _mm512_maskz_loadu_epi32(mask, writers + i);
            const __mmask16 named = _mm512_mask_cmpneq_epi32_mask(mask, writer, _mm512_set1_epi32(-1));
            const __m512i conflicts = _mm512_maskz_conflict_epi32(named, writer);
            const uint32_t earlier = (uint32_t)_mm512_reduce_or_epi32(conflicts);
            uint32_t targets[16];
            uint32_t ranks[16];
            _mm512_storeu_si512(targets, writer);
            _mm512_storeu_si512(ranks, _mm512_popcnt_epi32(conflicts));
            uint32_t lasts = (uint32_t)named & ~earlier;
            while (lasts != 0)
            {
                const uint32_t l = (uint32_t)__builtin_ctz(lasts);
                uses[targets[l]] += ranks[l] + 1;
                lasts &= lasts - 1;
            }
        }
        Tier1MoveReady ready = {
            .level = { bits, bits + words0, bits + words0 + words1 },
            .words = { words0, words1, words2 },
        };
        memset(bits, 0, ((uint64_t)words0 + words1 + words2) * 8);
        uint32_t remaining = 0;
        for (uint32_t i = 0; i < count; i += 16)
        {
            const uint32_t left = count - i;
            const __mmask16 mask = left >= 16 ? 0xffff : (__mmask16)((1u << left) - 1);
            const __m512i counts = _mm512_maskz_loadu_epi32(mask, uses + i);
            remaining += (uint32_t)__builtin_popcount(_mm512_mask_cmpneq_epi32_mask(mask, counts, _mm512_set1_epi32(-1)));
            uint32_t zero = _mm512_mask_cmpeq_epi32_mask(mask, counts, _mm512_setzero_si512());
            while (zero != 0)
            {
                tier1_move_ready_set(&ready, i + (uint32_t)__builtin_ctz(zero));
                zero &= zero - 1;
            }
        }
        uint32_t cursor = 0;
        uint32_t preserved = UINT32_MAX;
        while (remaining != 0)
        {
            uint32_t chosen = tier1_move_ready_take(&ready);
            if (chosen == UINT32_MAX)
            {
                // Every residual destination has exactly one reader: disjoint cycles. Save the lowest pending one; its
                // one reader reads scratch, and only that reader names it as writer from now on, so `preserved` needs
                // no reset. The cursor only advances: moves before it are done.
                uint32_t found = 0;
                while (found == 0)
                {
                    const uint32_t left = count - cursor;
                    const __mmask16 mask = left >= 16 ? 0xffff : (__mmask16)((1u << left) - 1);
                    found = _mm512_mask_cmpneq_epi32_mask(mask, _mm512_maskz_loadu_epi32(mask, uses + cursor), _mm512_set1_epi32(-1));
                    cursor += found == 0 ? 16 : (uint32_t)__builtin_ctz(found);
                }
                chosen = cursor;
                preserved = chosen;
                output.sources[output.count] = input->destinations[chosen];
                output.destinations[output.count] = input->scratch;
                output.count += 1;
            }
            const uint32_t writer = writers[chosen];
            const bool from_scratch = writer != UINT32_MAX && writer == preserved;
            output.sources[output.count] = from_scratch ? input->scratch : input->sources[chosen];
            output.destinations[output.count] = input->destinations[chosen];
            output.count += 1;
            uses[chosen] = UINT32_MAX;
            remaining -= 1;
            if (!from_scratch && writer != UINT32_MAX)
            {
                uses[writer] -= 1;
                if (uses[writer] == 0)
                {
                    tier1_move_ready_set(&ready, writer);
                }
            }
        }
        arena_pop_to(arena, retained);
        *result = output;
    }
    if (error != TIER1_ALLOCATION_OK)
    {
        arena_pop_to(arena, saved);
    }
    return error;
}

// Sequentializes a parallel assignment (docs/tier1-allocation.md): the register form up to 32 moves, the wide form
// beyond; each is the only code for its range, and both give the policy's one order.
static __attribute__((unused)) Tier1AllocationError tier1_resolve_moves(const Tier1ParallelMoves* input, Arena* arena, Tier1ResolvedMoves* result)
{
    Tier1AllocationError error = TIER1_ALLOCATION_INVALID;
    if (tier1_resolve_moves_accepts(input, arena, result))
    {
        error = input->count <= BUSTER_TIER1_MOVE_REGISTER_COUNT ? tier1_resolve_moves_register(input, arena, result) : tier1_resolve_moves_wide(input, arena, result);
    }
    return error;
}
