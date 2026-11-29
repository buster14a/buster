// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #2995: headers in layout order, followed by latches in reverse order, model a nest of for loops. Each header's
// counter phi stays live through every inner header and its own latch, so a small input has quadratically many
// intervals. Preparation must use the interval representation bound, independently of the input-value bound.

static bool tier1_cfg_test_nested_loops(Arena* output, uint32_t loops, Tier1CfgInput* input)
{
    const uint32_t blocks = 2 * loops + 2;
    const uint32_t exit = blocks - 1;
    const uint32_t edges = 3 * loops + 1;
    const uint32_t values = 2 * loops + 2;
    const uint32_t uses = 3 * loops;
    uint32_t* starts = arena_push_array(output, blocks + 1, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* successor_offsets = arena_push_array(output, blocks + 1, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* successors = arena_push_array(output, edges, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* predecessor_offsets = arena_push_array(output, blocks + 1, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* predecessors = arena_push_array(output, edges, sizeof(uint32_t), _Alignof(uint32_t));
    uint8_t* classes = arena_push(output, values, 1);
    uint32_t* allowed = arena_push_array(output, values, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* definitions = arena_push_array(output, values, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* use_offsets = arena_push_array(output, values + 1, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* use_positions = arena_push_array(output, uses, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* phi_offsets = arena_push_array(output, blocks + 1, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* phi_values = arena_push_array(output, loops, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* phi_operand_offsets = arena_push_array(output, loops + 1, sizeof(uint32_t), _Alignof(uint32_t));
    uint32_t* phi_operands = arena_push_array(output, 2 * loops, sizeof(uint32_t), _Alignof(uint32_t));
    const bool built = loops != 0 && starts != NULL && successor_offsets != NULL && successors != NULL && predecessor_offsets != NULL && predecessors != NULL && classes != NULL &&
                       allowed != NULL && definitions != NULL && use_offsets != NULL && use_positions != NULL && phi_offsets != NULL && phi_values != NULL && phi_operand_offsets != NULL && phi_operands != NULL;
    if (built)
    {
        uint32_t successors_written = 0;
        uint32_t predecessors_written = 0;
        for (uint32_t b = 0; b < blocks; b += 1)
        {
            starts[b] = 4 * b;
            successor_offsets[b] = successors_written;
            predecessor_offsets[b] = predecessors_written;
            phi_offsets[b] = b == 0 ? 0 : b <= loops ? b - 1 : loops;
            if (b == 0)
            {
                successors[successors_written] = 1;
                successors_written += 1;
            }
            else if (b <= loops)
            {
                const uint32_t latch = 2 * loops + 1 - b;
                successors[successors_written] = b + 1;
                successors[successors_written + 1] = latch + 1;
                successors_written += 2;
                predecessors[predecessors_written] = b - 1;
                predecessors[predecessors_written + 1] = latch;
                predecessors_written += 2;
            }
            else if (b != exit)
            {
                const uint32_t header = 2 * loops + 1 - b;
                successors[successors_written] = header;
                successors_written += 1;
                predecessors[predecessors_written] = header == loops ? header : header + 1;
                predecessors_written += 1;
            }
            else
            {
                predecessors[predecessors_written] = 1;
                predecessors_written += 1;
            }
        }
        starts[blocks] = 4 * blocks;
        successor_offsets[blocks] = successors_written;
        predecessor_offsets[blocks] = predecessors_written;
        phi_offsets[blocks] = loops;
        for (uint32_t v = 0; v < values; v += 1)
        {
            classes[v] = BUSTER_TIER1_ALLOCATE_GPR;
            allowed[v] = 0xf;
        }
        definitions[0] = 1;
        definitions[1] = 2;
        use_offsets[0] = 0;
        for (uint32_t k = 0; k < loops; k += 1)
        {
            use_positions[k] = starts[k + 1] + 2;
        }
        use_offsets[1] = loops;
        for (uint32_t k = 0; k < loops; k += 1)
        {
            const uint32_t header = k + 1;
            const uint32_t latch = 2 * loops - k;
            const uint32_t counter = 2 + 2 * k;
            const uint32_t first_use = loops + 2 * k;
            definitions[counter] = starts[header];
            definitions[counter + 1] = starts[latch] + 2;
            use_offsets[counter] = first_use;
            use_positions[first_use] = starts[header] + 1;
            use_positions[first_use + 1] = starts[latch] + 1;
            use_offsets[counter + 1] = first_use + 2;
            phi_values[k] = counter;
            phi_operand_offsets[k] = 2 * k;
            phi_operands[2 * k] = 1;
            phi_operands[2 * k + 1] = counter + 1;
        }
        use_offsets[values] = uses;
        phi_operand_offsets[loops] = 2 * loops;
        *input = (Tier1CfgInput){
            .block_starts = starts,
            .successor_offsets = successor_offsets,
            .successors = successors,
            .predecessor_offsets = predecessor_offsets,
            .predecessors = predecessors,
            .classes = classes,
            .allowed_registers = allowed,
            .definitions = definitions,
            .use_offsets = use_offsets,
            .use_positions = use_positions,
            .phi_offsets = phi_offsets,
            .phi_values = phi_values,
            .phi_operand_offsets = phi_operand_offsets,
            .phi_operands = phi_operands,
            .block_count = blocks,
            .edge_count = edges,
            .value_count = values,
            .use_count = uses,
            .phi_count = loops,
            .position_count = starts[blocks],
            .registers = {
                0xf,
                0,
                0,
            },
            .scratch_registers = {
                11,
                15,
                0,
            },
        };
    }
    return built;
}

static void tier1_cfg_test_interval_capacity(Tier1CfgTestTally* tally, Arena* output, Arena* scratch)
{
    const uint32_t depths[] = {
        1,
        31,
        2000,
    };
    for (uint32_t k = 0; k < BUSTER_ARRAY_LENGTH(depths); k += 1)
    {
        const uint64_t saved = output->length;
        const uint64_t scratch_saved = scratch->length;
        Tier1CfgInput input = { 0 };
        const bool built = tier1_cfg_test_nested_loops(output, depths[k], &input);
        tier1_cfg_test_expect(tally, built, "nested-loop interval fixture memory");
        if (built)
        {
            const uint64_t mark = output->length;
            Tier1CfgPrepared prepared = { 0 };
            const Tier1CfgError error = tier1_cfg_prepare(&input, output, scratch, &prepared);
            tier1_cfg_test_expect(tally, error == TIER1_CFG_OK, "nested loops prepare beyond the former one-million-interval bound");
            if (error == TIER1_CFG_OK)
            {
                const Tier1CfgAllocation* allocation = &prepared.candidate;
                const uint64_t minimum = (uint64_t)depths[k] * (depths[k] + 1) / 2;
                bool complete = allocation->intervals.count >= minimum && allocation->value_interval_offsets[input.value_count] == allocation->intervals.count;
                for (uint32_t loop = 0; complete && loop < depths[k]; loop += 1)
                {
                    const uint32_t value = 2 + 2 * loop;
                    const uint32_t first = allocation->value_interval_offsets[value];
                    const uint32_t end = allocation->value_interval_offsets[value + 1];
                    const uint32_t header = loop + 1;
                    const uint32_t latch = 2 * depths[k] - loop;
                    complete = end > first && end - first >= depths[k] - loop && allocation->intervals.starts[first] == input.block_starts[header] &&
                               allocation->intervals.ends[end - 1] > input.block_starts[latch] + 1;
                }
                tier1_cfg_test_expect(tally, complete, "each nested counter retains its ranges through all inner headers and its latch use");
                tier1_cfg_test_expect(tally, depths[k] != 2000 || allocation->intervals.count > (1u << 20), "the deep fixture crosses the old capacity failure");
                tier1_cfg_release(&prepared, scratch);
            }
            tier1_cfg_test_expect(tally, scratch->length == scratch_saved, "nested-loop preparation restores scratch");
            arena_pop_to(output, mark);
            if (depths[k] <= 31)
            {
                tier1_cfg_test_lists_case(tally, &input, output, scratch);
                tier1_cfg_test_case(tally, &input, output, scratch, "nested loops", false, 0, 0, true);
            }
        }
        arena_pop_to(output, saved);
    }
}
