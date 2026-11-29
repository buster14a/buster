// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #2995: derived live intervals can outnumber the input values by orders of magnitude. Exercise the allocator
// past the former one-million-interval limit, with required uses and high-numbered interval hints, and retain
// transactional failures for insufficient storage and unrepresentable event counts.

static void tier1_allocation_test_capacity(Tier1AllocationTestTally* tally)
{
    const uint32_t count = (1u << 20) + 17;
    Arena arena = arena_reserve(UINT64_C(256) << 20);
    uint32_t* starts = arena_push_array(&arena, count, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* ends = arena_push_array(&arena, count, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* values = arena_push_array(&arena, count, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* allowed = arena_push_array(&arena, count, sizeof(uint32_t), _Alignof(uint32_t));
    uint8_t* classes = arena_push(&arena, count, 1);
    uint32_t* uses = arena_push_array(&arena, (uint64_t)count + 1, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* hints = arena_push_array(&arena, count, sizeof(uint32_t), _Alignof(uint32_t));
    const bool built = starts != NULL && ends != NULL && values != NULL && allowed != NULL && classes != NULL && uses != NULL && hints != NULL;
    tier1_allocation_test_expect(tally, built, "large-interval fixture memory");
    if (built)
    {
        for (uint32_t i = 0; i < count; i += 1)
        {
            starts[i] = 2 * i;
            ends[i] = 2 * i + 1;
            values[i] = 0;
            allowed[i] = 1;
            classes[i] = BUSTER_TIER1_ALLOCATE_GPR;
            uses[i] = i != 0;
            hints[i] = i != 0 ? (i - 1) | BUSTER_TIER1_ALLOCATE_HINT_EXIT : UINT32_MAX;
        }
        uses[count] = 2;
        const uint32_t positions[] = {
            0,
            2 * (count - 1),
        };
        const uint8_t required[] = {
            1,
            1,
        };
        const Tier1AllocationInput input = {
            .starts = starts,
            .ends = ends,
            .values = values,
            .allowed_registers = allowed,
            .classes = classes,
            .hint_values = values,
            .hint_intervals = hints,
            .use_offsets = uses,
            .use_positions = positions,
            .use_required = required,
            .use_count = 2,
            .count = count,
            .value_count = 1,
            .position_count = 2 * count,
            .registers = {
                3,
                0,
                0,
            },
        };
        const uint64_t saved = arena.length;
        Tier1Allocation result = { 0 };
        const Tier1AllocationError error = tier1_allocate(&input, &arena, &result);
        bool exact = error == TIER1_ALLOCATION_OK && result.interval_count == count && result.fragment_count == count && result.spill_count == 0 && result.splits == 0;
        for (uint32_t i = 0; exact && i < count; i += 1)
        {
            exact = result.fragment_offsets[i] == i && result.starts[i] == starts[i] && result.ends[i] == ends[i] &&
                    result.kinds[i] == BUSTER_TIER1_ALLOCATE_REGISTER && result.registers[i] == 0;
        }
        exact = exact && result.fragment_offsets[count] == count && result.value_registers[0] == 0;
        tier1_allocation_test_expect(tally, exact, "more than one million intervals retain exact required-use allocations and exit hints");
        arena_pop_to(&arena, saved);

        Arena bounded = arena;
        bounded.capacity = saved;
        const Tier1Allocation before = {
            .fragment_count = 17,
            .retained_bytes = 29,
        };
        result = before;
        const Tier1AllocationError exhausted = tier1_allocate_impl(&input, &bounded, &result);
        tier1_allocation_test_expect(tally, exhausted == TIER1_ALLOCATION_CAPACITY && bounded.length == saved && memcmp(&result, &before, sizeof(result)) == 0,
                                    "large-interval storage exhaustion preserves the arena and result");

        Tier1AllocationInput invalid = input;
        invalid.count = BUSTER_TIER1_ALLOCATE_MAX_INTERVALS + 1;
        result = before;
        const Tier1AllocationError overflow = tier1_allocate_impl(&invalid, &arena, &result);
        tier1_allocation_test_expect(tally, overflow == TIER1_ALLOCATION_INVALID && arena.length == saved && memcmp(&result, &before, sizeof(result)) == 0,
                                    "an interval count exceeding the event representation is rejected before reading columns");
        invalid = input;
        invalid.value_count = BUSTER_TIER1_ALLOCATE_MAX_INPUTS + 1;
        tier1_allocation_test_expect(tally, !tier1_allocation_input_valid(&invalid), "the original input-value bound remains in force");
    }
    arena_release(&arena);
}
