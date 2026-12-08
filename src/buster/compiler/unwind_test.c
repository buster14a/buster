// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// Independent decoding of the emitted call-frame program, frozen bytes, the row writer's bytes for the shapes written in parts, bounded-tail checks and native
// consumers. The row oracle models the stack after each machine transition; it does not reuse the writer's tables.

typedef struct UnwindTestReader UnwindTestReader;
struct UnwindTestReader
{
    const uint8_t* bytes;
    uint64_t at;
    uint64_t end;
    bool valid;
};

static uint64_t unwind_test_integer(UnwindTestReader* reader, uint32_t width)
{
    uint64_t value = 0;
    if (width > 8 || reader->at > reader->end || width > reader->end - reader->at)
    {
        reader->valid = false;
    }
    else
    {
        for (uint32_t i = 0; i < width; i += 1)
        {
            value |= (uint64_t)reader->bytes[reader->at + i] << (8 * i);
        }
        reader->at += width;
    }
    return value;
}

static uint64_t unwind_test_uleb(UnwindTestReader* reader)
{
    uint64_t value = 0;
    uint32_t shift = 0;
    uint64_t byte = 0;
    do
    {
        byte = unwind_test_integer(reader, 1);
        reader->valid &= shift < 63;
        if (reader->valid)
        {
            value |= (byte & 127) << shift;
        }
        shift += 7;
    } while (reader->valid && (byte & 128) != 0);
    return value;
}

typedef struct UnwindTestRow UnwindTestRow;
struct UnwindTestRow
{
    uint64_t cfa;
    uint32_t cfa_register;
    int64_t rules[17];
};

// The row a frame pointer's function must have at `pc`: the CFA rsp + 8 before rbp's push and after its pop, rsp + 16
// between the push and its mov, rbp + 16 from the mov to rbp's pop; rbp at CFA - 16 from its push to its pop; and the
// i-th other push's register at CFA - 24 - 8i from its push to its pop, the pops in reverse.
static bool unwind_test_pointer_row(const UnwindFunction* function, uint32_t pc, const UnwindTestRow* row)
{
    const uint32_t registers[] = { 3, 6, 12, 13, 14, 15 };
    const uint32_t pushes = (uint32_t)__builtin_popcount(function->saved);
    const uint32_t popped = function->offsets[2 + 2 * pushes];
    const bool pushed = pc >= function->offsets[0] && pc < popped;
    const bool based = pc >= function->offsets[1] && pc < popped;
    bool valid = row->cfa_register == (based ? 6u : 7u) && row->cfa == (pushed ? 16u : 8u) && row->rules[16] == -8 && row->rules[6] == (pushed ? -16 : 0);
    uint32_t ordinal = 0;
    for (uint32_t i = 0; i < 6; i += 1)
    {
        int64_t expected = 0;
        if (i != 1 && (function->saved & (1u << i)) != 0)
        {
            const uint32_t saved_at = function->offsets[2 + ordinal];
            const uint32_t restored_at = function->offsets[2 + pushes + (pushes - 1 - ordinal)];
            expected = pc >= saved_at && pc < restored_at ? -(int64_t)(24 + 8 * ordinal) : 0;
            ordinal += 1;
        }
        valid &= i == 1 || row->rules[registers[i]] == expected;
    }
    return valid;
}

// The row a function without a frame pointer must have at `pc`.
static bool unwind_test_fixed_row(const UnwindFunction* function, uint32_t pc, const UnwindTestRow* row)
{
    const uint32_t registers[] = { 3, 6, 12, 13, 14, 15 };
    const uint32_t pushes = (uint32_t)__builtin_popcount(function->saved);
    uint32_t pushed = 0;
    uint32_t popped = 0;
    for (uint32_t i = 0; i < pushes; i += 1)
    {
        pushed += pc >= function->offsets[i];
        popped += pc >= function->offsets[pushes + 2 * (function->frame_size != 0) + i];
    }
    const bool allocated = function->frame_size != 0 && pc >= function->offsets[pushes] && pc < function->offsets[pushes + 1];
    bool valid = popped <= pushed && row->cfa_register == 7 && row->cfa == 8 + 8 * (pushed - popped) + (allocated ? function->frame_size : 0) &&
                 row->rules[16] == -8;
    uint32_t ordinal = 0;
    for (uint32_t i = 0; i < 6; i += 1)
    {
        int64_t expected = 0;
        if ((function->saved & (1u << i)) != 0)
        {
            expected = ordinal < pushed - popped ? -(int64_t)(16 + 8 * ordinal) : 0;
            ordinal += 1;
        }
        valid &= row->rules[registers[i]] == expected;
    }
    return valid;
}

// The row at `pc`: the stack's as the function's transitions before it leave it, a tail call's teardown (#147) from its
// first transition to its jump's end read as an epilogue of its own, the body's frame again after the jump. An open
// function (#177) has no epilogue at its end: its epilogue's transitions are past every pc.
static bool unwind_test_row(const UnwindFunction* function, uint32_t pc, const UnwindTestRow* row)
{
    UnwindFunction effective = *function;
    const uint32_t per = unwind_tail_events(function);
    const uint32_t prologue = unwind_prologue_events(function);
    for (uint32_t event = prologue; function->open != 0 && event < prologue + per - 1; event += 1)
    {
        effective.offsets[event] = UINT32_MAX;
    }
    for (uint32_t tail = 0; tail < function->tail_count; tail += 1)
    {
        const uint32_t* events = function->tails + (uint64_t)tail * per;
        if (pc >= events[0] && pc < events[per - 1])
        {
            memcpy(effective.offsets + prologue, events, (per - 1) * sizeof(uint32_t));
        }
    }
    return function->pointer != 0 ? unwind_test_pointer_row(&effective, pc, row) : unwind_test_fixed_row(&effective, pc, row);
}

// The `index`-th of a function's transitions in address order: its prologue's, its tail calls', then its epilogue's.
static uint32_t unwind_test_event(const UnwindFunction* function, uint32_t index)
{
    const uint32_t prologue = unwind_prologue_events(function);
    const uint64_t tail_events = (uint64_t)function->tail_count * unwind_tail_events(function);
    return index < prologue ? function->offsets[index] : index < prologue + tail_events ? function->tails[index - prologue] : function->offsets[index - tail_events];
}

static bool unwind_test_instructions(UnwindTestReader* reader, UnwindTestRow* row, const UnwindTestRow* initial, const UnwindFunction* function)
{
    uint32_t pc = 0;
    uint32_t transitions = 0;
    const uint64_t total = function != 0 ? function->event_count + (uint64_t)function->tail_count * unwind_tail_events(function) : 0;
    // The rows DW_CFA_remember_state keeps, which a tail call's DW_CFA_restore_state takes back.
    UnwindTestRow remembered[4];
    uint32_t depth = 0;
    while (reader->valid && reader->at < reader->end)
    {
        const uint32_t op = (uint32_t)unwind_test_integer(reader, 1);
        if (op == 0)
        {
            // Padding does not change the row.
        }
        else if ((op & 0xc0) == 0x40 || op == 2 || op == 3 || op == 4)
        {
            const uint64_t delta = (op & 0xc0) == 0x40 ? op & 63 : unwind_test_integer(reader, 1u << (op - 2));
            // Decode independently of the writer and require the shortest encoding, not merely an equivalent PC.
            const bool shortest = op == 2 ? delta >= 64 : op == 3 ? delta >= 256 : op == 4 ? delta >= 65536 : true;
            reader->valid &= function != 0 && delta != 0 && delta <= UINT32_MAX - pc && shortest;
            if (reader->valid)
            {
                reader->valid &= unwind_test_row(function, pc, row);
                pc += (uint32_t)delta;
                reader->valid &= transitions < total && pc == unwind_test_event(function, transitions);
                transitions += 1;
            }
        }
        else if (op == 0x0a)
        {
            reader->valid &= depth < BUSTER_ARRAY_LENGTH(remembered);
            if (reader->valid)
            {
                remembered[depth] = *row;
                depth += 1;
            }
        }
        else if (op == 0x0b)
        {
            reader->valid &= depth != 0;
            if (reader->valid)
            {
                depth -= 1;
                *row = remembered[depth];
            }
        }
        else if (op == 0x0c)
        {
            row->cfa_register = (uint32_t)unwind_test_uleb(reader);
            row->cfa = unwind_test_uleb(reader);
        }
        else if (op == 0x0e)
        {
            row->cfa = unwind_test_uleb(reader);
        }
        else if (op == 0x0d)
        {
            row->cfa_register = (uint32_t)unwind_test_uleb(reader);
        }
        else if (op == 8)
        {
            const uint64_t reg = unwind_test_uleb(reader);
            reader->valid &= reg < 17;
            if (reader->valid)
            {
                row->rules[reg] = 0;
            }
        }
        else if ((op & 0xc0) == 0x80)
        {
            const uint32_t reg = op & 63;
            const uint64_t offset = unwind_test_uleb(reader);
            reader->valid &= reg < 17 && offset <= INT64_MAX / 8;
            if (reader->valid)
            {
                row->rules[reg] = -(int64_t)(offset * 8);
            }
        }
        else if ((op & 0xc0) == 0xc0)
        {
            const uint32_t reg = op & 63;
            reader->valid &= reg < 17 && initial != 0;
            if (reader->valid)
            {
                row->rules[reg] = initial->rules[reg];
            }
        }
        else
        {
            reader->valid = false;
        }
    }
    if (function != 0 && reader->valid)
    {
        reader->valid &= transitions == total && depth == 0 && unwind_test_row(function, pc, row);
    }
    return reader->valid;
}

// A CIE at the reader's place: its fields, and the initial row its instructions give, into `initial`.
static bool unwind_test_cie(UnwindTestReader* reader, UnwindTestRow* initial, uint64_t size)
{
    const uint64_t begin = reader->at;
    const uint64_t cie_length = unwind_test_integer(reader, 4);
    const uint64_t cie_end = reader->at + cie_length;
    reader->valid &= cie_length != 0 && cie_end <= size && (begin & 7) == 0;
    reader->valid &= unwind_test_integer(reader, 4) == 0 && unwind_test_integer(reader, 1) == 1;
    reader->valid &= unwind_test_integer(reader, 1) == 'z' && unwind_test_integer(reader, 1) == 'R' && unwind_test_integer(reader, 1) == 0;
    reader->valid &= unwind_test_uleb(reader) == 1 && unwind_test_integer(reader, 1) == 0x78 && unwind_test_integer(reader, 1) == 16;
    reader->valid &= unwind_test_uleb(reader) == 1 && unwind_test_integer(reader, 1) == 0x1b;
    *initial = (UnwindTestRow){ 0 };
    for (uint32_t reg = 0; reg < 17; reg += 1)
    {
        initial->rules[reg] = INT64_MAX;
    }
    reader->end = cie_end;
    reader->valid &= unwind_test_instructions(reader, initial, 0, 0);
    reader->end = size;
    return reader->valid;
}

// The output's records: a CIE per FDE, or with UnwindOutput.shared one CIE first, which every FDE points back to.
static bool unwind_test_decode(const UnwindFunction* functions, uint32_t count, const UnwindOutput* output)
{
    UnwindTestReader reader = {
        .bytes = output->bytes,
        .end = output->size,
        .valid = true,
    };
    UnwindTestRow initial = { 0 };
    if (output->shared && count != 0)
    {
        unwind_test_cie(&reader, &initial, output->size);
    }
    for (uint32_t i = 0; reader.valid && i < count; i += 1)
    {
        const uint64_t begin = output->shared ? 0 : reader.at;
        if (!output->shared)
        {
            unwind_test_cie(&reader, &initial, output->size);
        }
        const uint64_t fde_length = unwind_test_integer(&reader, 4);
        const uint64_t fde_end = reader.at + fde_length;
        const uint64_t pointer = reader.at;
        reader.valid &= fde_end <= output->size && (fde_end & 7) == 0 && unwind_test_integer(&reader, 4) == pointer - begin;
        reader.valid &= reader.at == output->locations[i] && unwind_test_integer(&reader, 4) == 0;
        reader.valid &= unwind_test_integer(&reader, 4) == functions[i].size && unwind_test_uleb(&reader) == 0;
        UnwindTestRow row = initial;
        reader.end = fde_end;
        reader.valid &= unwind_test_instructions(&reader, &row, &initial, &functions[i]);
        reader.end = output->size;
    }
    return reader.valid && reader.at == output->size;
}

// Every advance-width boundary, rotated across shapes so different holes in a template require different widths.
static uint32_t unwind_test_delta(uint32_t index)
{
    const uint32_t deltas[] = {
        1,
        63,
        64,
        255,
        256,
        65535,
        65536,
        65537,
    };
    return deltas[index % BUSTER_ARRAY_LENGTH(deltas)];
}

static UnwindFunction unwind_test_description(uint32_t saved, uint32_t frame)
{
    UnwindFunction function = {
        .frame_size = frame,
        .saved = (uint8_t)saved,
        .event_count = (uint8_t)(2 * __builtin_popcount(saved) + 2 * (frame != 0)),
    };
    uint32_t offset = 0;
    for (uint32_t event = 0; event < function.event_count; event += 1)
    {
        offset += unwind_test_delta(event + saved + (frame != 0));
        function.offsets[event] = offset;
    }
    function.size = offset + 1;
    return function;
}

// A frame pointer's description of the other saves `saved` (RBP's bit clear), spaced as unwind_test_description's.
static UnwindFunction unwind_test_pointer_description(uint32_t saved)
{
    UnwindFunction function = {
        .saved = (uint8_t)saved,
        .pointer = 1,
        .event_count = (uint8_t)(2 * __builtin_popcount(saved) + 3),
    };
    uint32_t offset = 0;
    for (uint32_t event = 0; event < function.event_count; event += 1)
    {
        offset += unwind_test_delta(event + saved);
        function.offsets[event] = offset;
    }
    function.size = offset + 1;
    return function;
}

// A description of `saved`'s pushes and a frame of `frame` bytes, or a frame pointer's, with `tail_count` tail calls (#147),
// whose events go into `tails` (unwind_tail_events each): its prologue's transitions, each tail call's teardown's and
// jump's, then its epilogue's, spaced as unwind_test_description's.
static UnwindFunction unwind_test_tail_description(uint32_t saved, uint32_t frame, bool pointer, uint32_t tail_count, uint32_t* tails)
{
    UnwindFunction function = pointer ? unwind_test_pointer_description(saved) : unwind_test_description(saved, frame);
    function.tail_count = tail_count;
    function.tails = tail_count != 0 ? tails : 0;
    const uint32_t prologue = unwind_prologue_events(&function);
    const uint32_t tail_events = tail_count * unwind_tail_events(&function);
    uint32_t offset = 0;
    for (uint32_t step = 0; step < function.event_count + tail_events; step += 1)
    {
        offset += unwind_test_delta(step + saved + (frame != 0));
        if (step < prologue)
        {
            function.offsets[step] = offset;
        }
        else if (step < prologue + tail_events)
        {
            tails[step - prologue] = offset;
        }
        else
        {
            function.offsets[step - tail_events] = offset;
        }
    }
    function.size = offset + 1;
    return function;
}

// An open description (UnwindFunction.open, #177): unwind_test_tail_description's without the epilogue at its end, its
// `tail_count` returns or tail calls each a teardown of its own.
static UnwindFunction unwind_test_open_description(uint32_t saved, uint32_t frame, bool pointer, uint32_t tail_count, uint32_t* tails)
{
    UnwindFunction function = unwind_test_tail_description(saved, frame, pointer, tail_count, tails);
    function.open = 1;
    function.event_count = (uint8_t)unwind_prologue_events(&function);
    for (uint32_t event = function.event_count; event < BUSTER_UNWIND_EVENTS; event += 1)
    {
        function.offsets[event] = 0;
    }
    return function;
}

// Every save mask's descriptions across the CFA LEB's widths, and each frame pointer's mask among them, with tail calls
// (#147) and open (#177), so that the batches write lanes in parts here and there: written as pairs and with one
// shared CIE, into bytes frozen when another writer wrote them too, each read back by the independent interpreter.
static bool unwind_test_emitters(void)
{
    const uint32_t thresholds[] = { 128, 16384, 2097152, 268435456 };
    static UnwindFunction functions[64 * 16];
    static uint32_t tail_events[64 * 4][3 * 8];
    uint32_t count = 0;
    uint32_t tailed = 0;
    for (uint32_t saved = 0; saved < 64; saved += 1)
    {
        const uint32_t base = 8 + 8 * (uint32_t)__builtin_popcount(saved);
        functions[count++] = unwind_test_description(saved, 0);
        functions[count++] = unwind_test_description(saved, 1);
        functions[count++] = unwind_test_description(saved, INT32_MAX);
        for (uint32_t width = 0; width < BUSTER_ARRAY_LENGTH(thresholds); width += 1)
        {
            functions[count++] = unwind_test_description(saved, thresholds[width] - base - 1);
            functions[count++] = unwind_test_description(saved, thresholds[width] - base);
        }
        if ((saved & 2) == 0)
        {
            functions[count++] = unwind_test_pointer_description(saved);
        }
        // One to three tail calls, with a frame or none, and a frame pointer's.
        const uint32_t frames[] = { 0, 16, 4096, thresholds[1] - base };
        functions[count++] = unwind_test_tail_description(saved, frames[saved % 4], false, saved % 3 + 1, tail_events[tailed++]);
        if ((saved & 2) == 0)
        {
            functions[count++] = unwind_test_tail_description(saved, 0, true, (saved + 1) % 3 + 1, tail_events[tailed++]);
        }
        // Open, with no returns to three of them, with a frame or none, and a frame pointer's.
        functions[count++] = unwind_test_open_description(saved, frames[(saved + 1) % 4], false, saved % 4, tail_events[tailed++]);
        if ((saved & 2) == 0)
        {
            functions[count++] = unwind_test_open_description(saved, 0, true, (saved + 2) % 4, tail_events[tailed++]);
        }
    }
    bool valid = unwind_check(functions, count) == UNWIND_OK;
    static uint8_t bytes[64 * 16 * 384];
    static uint32_t locations[64 * 16];
    for (uint32_t shared = 0; shared < 2; shared += 1)
    {
        UnwindOutput output = {
            .bytes = bytes,
            .capacity = sizeof(bytes),
            .locations = locations,
            .location_capacity = count,
            .shared = shared != 0,
        };
        memset(bytes, 0xa5, sizeof(bytes));
        valid &= unwind_write(functions, count, &output) == UNWIND_OK && unwind_test_decode(functions, count, &output);
        // The bytes and locations, frozen (FNV-1a) while the vector writer and the exact one (unwind_write's `exact`
        // until #2924) wrote the same, and unchanged since the templates took the exact one's lanes (#3454): pairs,
        // then one shared CIE.
        static const uint64_t frozen[2] = { UINT64_C(0xf339e5aad4c85f73), UINT64_C(0x386e7d0eb0a3cfb0) };
        uint64_t digest = UINT64_C(0xcbf29ce484222325);
        for (uint64_t byte = 0; byte < output.size; byte += 1)
        {
            digest = (digest ^ bytes[byte]) * UINT64_C(0x100000001b3);
        }
        for (uint32_t location = 0; location < count; location += 1)
        {
            digest = (digest ^ locations[location]) * UINT64_C(0x100000001b3);
        }
        if (digest != frozen[shared])
        {
            printf("unwind-test: emitters' frozen digest, %s CIE: 0x%016llx, expected 0x%016llx (%llu bytes)\n", shared != 0 ? "shared" : "paired",
                   (unsigned long long)digest, (unsigned long long)frozen[shared], (unsigned long long)output.size);
            valid = false;
        }
        // Negative controls for the independent interpreter: corrupt the return-address rule and the first FDE's range.
        bytes[21] ^= 3;
        valid &= !unwind_test_decode(functions, count, &output);
        bytes[21] ^= 3;
        bytes[locations[0] + 4] ^= 1;
        valid &= !unwind_test_decode(functions, count, &output);
        bytes[locations[0] + 4] ^= 1;
        // Every refusal is before stores, including an insufficient location slice after the byte slice fits.
        for (uint32_t failure = 0; failure < 2; failure += 1)
        {
            UnwindOutput short_output = output;
            short_output.capacity = failure == 0 ? output.size - 1 : output.size;
            short_output.location_capacity = count - (failure != 0);
            memset(bytes, 0xa5, sizeof(bytes));
            memset(locations, 0xa5, sizeof(locations));
            valid &= unwind_write(functions, count, &short_output) == UNWIND_ERROR_CAPACITY && short_output.size == output.size;
            for (uint32_t byte = 0; byte < sizeof(bytes); byte += 1)
            {
                valid &= bytes[byte] == 0xa5;
            }
            for (uint32_t location = 0; location < count; location += 1)
            {
                valid &= locations[location] == 0xa5a5a5a5;
            }
        }
    }
    // The shared layout is the pairs' less a CIE per FDE but the first.
    UnwindOutput pairs = { .location_capacity = count };
    UnwindOutput shared = { .location_capacity = count, .shared = true };
    valid &= unwind_write(functions, count, &pairs) == UNWIND_ERROR_CAPACITY && unwind_write(functions, count, &shared) == UNWIND_ERROR_CAPACITY &&
             shared.size == pairs.size - (uint64_t)(count - 1) * BUSTER_UNWIND_CIE_BYTES;
    printf("unwind emitters: %u save/frame combinations, frame pointers and %u with tail calls or open among them, as pairs and with one CIE, independent CFI "
           "rows and atomic capacity refusal: %s\n",
           count, tailed, valid ? "pass" : "FAIL");
    return valid;
}

// Every shape the writer takes in parts (#3454): a frame pointer's, tail calls' and open ones, with from no tail call
// to more than three steps of their template's (each count that leaves a step partial among them), at every advance
// width. Each is written by the templates and, as its rows (unwind_function_rows), by the row writer, into the same
// bytes, and read back by the independent interpreter. The tail calls' events end at a page that can't be read.
static bool unwind_test_parts(void)
{
    enum
    {
        TAILS = 28,
        EVENTS = TAILS * 8,
        ROWS = 2 * BUSTER_UNWIND_EVENTS + TAILS * 16,
        BYTES = 4096,
    };
    const uint32_t tail_counts[] = { 0, 1, 2, 3, 4, 5, 7, 8, 9, 10, 17, 18, 19, TAILS };
    const uint32_t frames[] = { 0, 16, 4096 };
    static EmissionFrameRow rows[ROWS];
    static uint8_t fixed_bytes[BYTES];
    static uint8_t rows_bytes[BYTES];
    const uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE);
    uint8_t* mapping = mmap(0, 2 * page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool valid = mapping != MAP_FAILED && mprotect(mapping, page, PROT_READ | PROT_WRITE) == 0 && EVENTS * sizeof(uint32_t) <= page;
    uint32_t shapes = 0;
    for (uint32_t variant = 0; valid && variant < 64 * 4 * 2; variant += 1)
    {
        const uint32_t saved = variant & 63;
        const uint32_t way = variant >> 6 & 3;
        const bool open = variant >> 8 != 0;
        const bool pointer = way == 3;
        for (uint32_t t = 0; valid && (!pointer || (saved & 2) == 0) && t < BUSTER_ARRAY_LENGTH(tail_counts); t += 1)
        {
            const uint32_t tail_count = tail_counts[t];
            const uint32_t frame = pointer ? 0 : frames[way];
            const uint32_t per = (uint32_t)__builtin_popcount(saved) + (pointer || frame != 0 ? 1 : 0) + 1;
            uint32_t* tails = (uint32_t*)(mapping + page) - (uint64_t)tail_count * per;
            const UnwindFunction function = open ? unwind_test_open_description(saved, frame, pointer, tail_count, tails) :
                                                   unwind_test_tail_description(saved, frame, pointer, tail_count, tails);
            uint32_t fixed_location = 0;
            uint32_t rows_location = 0;
            UnwindOutput fixed = {
                .bytes = fixed_bytes,
                .capacity = BYTES,
                .locations = &fixed_location,
                .location_capacity = 1,
            };
            UnwindOutput program_output = {
                .bytes = rows_bytes,
                .capacity = BYTES,
                .locations = &rows_location,
                .location_capacity = 1,
            };
            const uint32_t row_count = unwind_function_rows(&function, rows, ROWS);
            const UnwindFunction program = {
                .size = function.size,
                .open = BUSTER_UNWIND_ROWS,
                .rows = row_count != 0 ? rows : 0,
                .row_count = row_count,
            };
            memset(fixed_bytes, 0xa5, BYTES);
            memset(rows_bytes, 0x5a, BYTES);
            valid &= per == unwind_tail_events(&function) && row_count <= ROWS && unwind_check(&function, 1) == UNWIND_OK && unwind_check(&program, 1) == UNWIND_OK;
            valid = valid && unwind_write(&function, 1, &fixed) == UNWIND_OK && unwind_write(&program, 1, &program_output) == UNWIND_OK;
            valid = valid && fixed.size == program_output.size && fixed.size < BYTES && memcmp(fixed_bytes, rows_bytes, fixed.size) == 0 && fixed_location == rows_location &&
                    fixed_bytes[fixed.size] == 0xa5 && unwind_test_decode(&function, 1, &fixed);
            if (!valid)
            {
                printf("unwind-test: parts: saved 0x%x, frame %u, %s%s%u tail calls: the templates' %" PRIu64 " bytes and the rows' %" PRIu64 " differ or misread\n", saved, frame,
                       pointer ? "a frame pointer, " : "", open ? "open, " : "", tail_count, fixed.size, program_output.size);
            }
            shapes += 1;
        }
    }
    if (mapping != MAP_FAILED)
    {
        munmap(mapping, 2 * page);
    }
    printf("unwind emitters: %u shapes in parts (frame pointers, 0 to %u tail calls, open frames) as the templates' bytes and their rows', guarded tail events: %s\n", shapes,
           (uint32_t)TAILS, valid ? "pass" : "FAIL");
    return valid;
}

// Frameless functions' tail calls (#4334): their FDE is the header's 17 bytes and the tail calls' steps, written without
// the template's holes, and sized once, in the capacity pass, its length stored last. A call of more than eight
// functions, frameless ones open and not with from no tail call to more than two steps of them at every advance width
// among other shapes, ends at a page that can't be written; each FDE is the row writer's for it, alone.
static bool unwind_test_frameless_tails(void)
{
    enum
    {
        COUNT = 2 * 20 + 3,
        ROWS = 2 * BUSTER_UNWIND_EVENTS + 20 * 16,
        BYTES = 4096,
    };
    static uint32_t tail_events[COUNT][20 * 8];
    static UnwindFunction functions[COUNT];
    static EmissionFrameRow rows[ROWS];
    static uint8_t rows_bytes[BYTES];
    static uint32_t locations[COUNT];
    for (uint32_t i = 0; i < COUNT; i += 1)
    {
        // Every tail count from none to nineteen, open and not, and a frame's, a frame pointer's and saves' lanes.
        functions[i] = i == COUNT - 3 ? unwind_test_tail_description(0, 64, false, 3, tail_events[i]) :
                       i == COUNT - 2 ? unwind_test_tail_description(0, 0, true, 2, tail_events[i]) :
                       i == COUNT - 1 ? unwind_test_description(0x11, 0) :
                       i % 2 != 0     ? unwind_test_open_description(0, 0, false, i / 2, tail_events[i]) :
                                        unwind_test_tail_description(0, 0, false, i / 2, tail_events[i]);
    }
    const uint64_t region = 2 * (uint64_t)sysconf(_SC_PAGESIZE);
    uint8_t* mapping = mmap(0, 2 * region, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool valid = mapping != MAP_FAILED && mprotect(mapping, region, PROT_READ | PROT_WRITE) == 0 && unwind_check(functions, COUNT) == UNWIND_OK;
    for (uint32_t shared = 0; valid && shared < 2; shared += 1)
    {
        UnwindOutput output = {
            .shared = shared != 0,
        };
        valid &= unwind_write(functions, COUNT, &output) == UNWIND_ERROR_CAPACITY && output.size <= region;
        output.bytes = valid ? mapping + region - output.size : 0;
        output.capacity = output.size;
        output.locations = locations;
        output.location_capacity = COUNT;
        valid = valid && memset(output.bytes, 0xa5, output.size) != 0 && unwind_write(functions, COUNT, &output) == UNWIND_OK && unwind_test_decode(functions, COUNT, &output);
        for (uint32_t i = 0; valid && i < COUNT; i += 1)
        {
            const uint32_t row_count = unwind_function_rows(&functions[i], rows, ROWS);
            const UnwindFunction program = {
                .size = functions[i].size,
                .open = BUSTER_UNWIND_ROWS,
                .rows = row_count != 0 ? rows : 0,
                .row_count = row_count,
            };
            uint32_t rows_location = 0;
            UnwindOutput alone = {
                .bytes = rows_bytes,
                .capacity = BYTES,
                .locations = &rows_location,
                .location_capacity = 1,
            };
            valid &= row_count <= ROWS && unwind_write(&program, 1, &alone) == UNWIND_OK;
            // A pair's FDE: the batch's at its location, its CIE pointer the batch's distance back to its CIE.
            const uint64_t fde = locations[i] - BUSTER_UNWIND_FDE_LOCATION;
            const uint64_t end = i + 1 < COUNT ? locations[i + 1] - BUSTER_UNWIND_FDE_LOCATION - (shared != 0 ? 0 : BUSTER_UNWIND_CIE_BYTES) : output.size;
            const uint32_t pointer = (uint32_t)(fde + 4 - (shared != 0 ? 0 : fde - BUSTER_UNWIND_CIE_BYTES));
            memcpy(rows_bytes + BUSTER_UNWIND_CIE_BYTES + 4, &pointer, sizeof(pointer));
            valid = valid && end - fde == alone.size - BUSTER_UNWIND_CIE_BYTES && memcmp(output.bytes + fde, rows_bytes + BUSTER_UNWIND_CIE_BYTES, end - fde) == 0;
            if (!valid)
            {
                printf("unwind-test: frameless tails: function %u, %s CIE: the batch's FDE and its rows' differ\n", i, shared != 0 ? "shared" : "paired");
            }
        }
    }
    if (mapping != MAP_FAILED)
    {
        munmap(mapping, 2 * region);
    }
    printf("unwind emitters: frameless functions' 0 to 19 tail calls, open and not, in a call of %u ending at a guard page, as their rows' FDEs: %s\n", (uint32_t)COUNT,
           valid ? "pass" : "FAIL");
    return valid;
}

// Compact records must use their exact aligned size, including when a full vector batch has a partial batch after
// it. Six saves and a 64-byte frame need 17 header + 14 advance + 46 rule bytes, aligned to an 80-byte FDE.
static bool unwind_test_compact(void)
{
    UnwindFunction functions[BUSTER_UNWIND_BATCH + 1];
    const uint32_t count = BUSTER_ARRAY_LENGTH(functions);
    for (uint32_t i = 0; i < count; i += 1)
    {
        functions[i] = unwind_test_description(63, 64);
        for (uint32_t event = 0; event < functions[i].event_count; event += 1)
        {
            functions[i].offsets[event] = event + 1;
        }
        functions[i].size = functions[i].event_count + 1;
    }
    uint8_t bytes[(BUSTER_UNWIND_BATCH + 1) * 120] = { 0 };
    uint32_t locations[BUSTER_UNWIND_BATCH + 1] = { 0 };
    bool valid = unwind_check(functions, count) == UNWIND_OK;
    for (uint32_t shared = 0; shared < 2; shared += 1)
    {
        const uint64_t expected = shared != 0 ? 40 + (uint64_t)count * 80 : (uint64_t)count * 120;
        UnwindOutput output = {
            .bytes = bytes,
            .capacity = expected,
            .locations = locations,
            .location_capacity = count,
            .shared = shared != 0,
        };
        valid &= unwind_write(functions, count, &output) == UNWIND_OK && output.size == expected && unwind_test_decode(functions, count, &output);
    }

    // A general row program starts at PC 0 and changes two rules at one PC. Neither case emits a zero advance;
    // positive deltas exercise both sides of all three width boundaries with literal expected bytes.
    const EmissionFrameRow rows[] = {
        {
            .offset = 0,
            .kind = EMISSION_FRAME_CFA_OFFSET,
            .value = 16,
        },
        {
            .offset = 0,
            .reg = 3,
            .kind = EMISSION_FRAME_OFFSET,
            .value = -16,
        },
        {
            .offset = 63,
            .kind = EMISSION_FRAME_CFA_OFFSET,
            .value = 24,
        },
        {
            .offset = 127,
            .kind = EMISSION_FRAME_CFA_OFFSET,
            .value = 32,
        },
        {
            .offset = 382,
            .kind = EMISSION_FRAME_CFA_OFFSET,
            .value = 40,
        },
        {
            .offset = 638,
            .kind = EMISSION_FRAME_CFA_OFFSET,
            .value = 48,
        },
        {
            .offset = 66173,
            .kind = EMISSION_FRAME_CFA_OFFSET,
            .value = 56,
        },
        {
            .offset = 131709,
            .kind = EMISSION_FRAME_CFA_OFFSET,
            .value = 64,
        },
        {
            .offset = 131709,
            .reg = 3,
            .kind = EMISSION_FRAME_RESTORE,
        },
        {
            .offset = 131709,
            .kind = EMISSION_FRAME_CFA_OFFSET,
            .value = 8,
        },
    };
    const uint8_t instructions[] =
        "\x0e\x10\x83\x02"
        "\x7f\x0e\x18"
        "\x02\x40\x0e\x20"
        "\x02\xff\x0e\x28"
        "\x03\x00\x01\x0e\x30"
        "\x03\xff\xff\x0e\x38"
        "\x04\x00\x00\x01\x00\x0e\x40"
        "\xc3\x0e\x08";
    const UnwindFunction program = {
        .size = 131710,
        .open = BUSTER_UNWIND_ROWS,
        .rows = rows,
        .row_count = BUSTER_ARRAY_LENGTH(rows),
    };
    valid &= unwind_check(&program, 1) == UNWIND_OK;
    for (uint32_t way = 0; way < 2; way += 1)
    {
        UnwindOutput output = {
            .bytes = bytes,
            .capacity = 96,
            .locations = locations,
            .location_capacity = 1,
            .shared = way != 0,
        };
        const bool written = unwind_write(&program, 1, &output) == UNWIND_OK && output.size == 96;
        valid &= written;
        if (written)
        {
            UnwindTestReader reader = {
                .bytes = output.bytes,
                .end = output.size,
                .valid = true,
            };
            UnwindTestRow initial;
            unwind_test_cie(&reader, &initial, output.size);
            reader.valid &= unwind_test_integer(&reader, 4) == 52 && unwind_test_integer(&reader, 4) == 44;
            reader.valid &= reader.at == output.locations[0] && unwind_test_integer(&reader, 4) == 0;
            reader.valid &= unwind_test_integer(&reader, 4) == program.size && unwind_test_uleb(&reader) == 0;
            for (uint32_t i = 0; i < sizeof(instructions) - 1; i += 1)
            {
                reader.valid &= unwind_test_integer(&reader, 1) == instructions[i];
            }
            while (reader.valid && reader.at < reader.end)
            {
                reader.valid &= unwind_test_integer(&reader, 1) == 0;
            }
            valid &= reader.valid && reader.at == output.size;
        }
    }
    // The full-width CFA and slot operands cross a packet's eight-byte boundary. A remember row does not advance
    // the PC, even here where its offset is greater than the last encoded row's.
    const EmissionFrameRow wide_rows[] = {
        { .offset = 65536, .reg = 11, .kind = EMISSION_FRAME_CFA, .value = INT64_MAX },
        { .offset = 65536, .reg = 125, .kind = EMISSION_FRAME_OFFSET, .value = INT64_MIN },
        { .offset = 65537, .reg = 3, .kind = EMISSION_FRAME_OFFSET, .value = INT64_MAX - 7 },
        { .offset = 65538, .kind = EMISSION_FRAME_REMEMBER_STATE },
        { .offset = 65539, .kind = EMISSION_FRAME_RESTORE_STATE },
    };
    const uint8_t wide_instructions[] =
        "\x04\x00\x00\x01\x00\x0c\x0b\xff\xff\xff\xff\xff\xff\xff\xff\x7f"
        "\x11\x7d\x80\x80\x80\x80\x80\x80\x80\x80\x10"
        "\x41\x11\x03\x81\x80\x80\x80\x80\x80\x80\x80\x70"
        "\x0a\x42\x0b\x00\x00\x00\x00\x00";
    const UnwindFunction wide = {
        .size = 65540,
        .open = BUSTER_UNWIND_ROWS,
        .rows = wide_rows,
        .row_count = BUSTER_ARRAY_LENGTH(wide_rows),
    };
    memset(bytes, 0x5a, sizeof(bytes));
    locations[0] = UINT32_MAX;
    UnwindOutput output = {
        .bytes = bytes,
        .capacity = 103,
        .locations = locations,
        .location_capacity = 1,
        .shared = true,
    };
    valid &= unwind_check(&wide, 1) == UNWIND_OK && unwind_write(&wide, 1, &output) == UNWIND_ERROR_CAPACITY && output.size == 104 && locations[0] == UINT32_MAX;
    for (uint32_t i = 0; i < 104; i += 1)
    {
        valid &= bytes[i] == 0x5a;
    }
    output.capacity += 1;
    valid &= unwind_write(&wide, 1, &output) == UNWIND_OK && output.size == 104 && locations[0] == BUSTER_UNWIND_LOCATION &&
             memcmp(bytes + BUSTER_UNWIND_CIE_BYTES + 17, wide_instructions, sizeof(wide_instructions) - 1) == 0;
    for (uint32_t i = 104; i < 120; i += 1)
    {
        valid &= bytes[i] == 0x5a;
    }
    printf("unwind compact advances: exact capacities, width boundaries, wide operands and rows at unchanged PCs: %s\n", valid ? "pass" : "FAIL");
    return valid;
}

static bool unwind_test_diagnostics(void)
{
    const UnwindFunction good = unwind_test_description(63, 4096);
    bool valid = unwind_check(0, 0) == UNWIND_OK && unwind_check(0, 1) == UNWIND_ERROR_INVALID;
    for (uint32_t change = 0; change < 8; change += 1)
    {
        UnwindFunction bad = good;
        switch (change)
        {
            case 0: bad.size = 0; break;
            case 1: bad.saved = 64; break;
            case 2: bad.open = 2; break;
            case 3: bad.event_count -= 1; break;
            case 4: bad.offsets[1] = bad.offsets[0]; break;
            case 5: bad.offsets[13] = bad.size; break;
            case 6: bad.size = (uint32_t)INT32_MAX + 1; break;
            case 7: bad.frame_size = (uint32_t)INT32_MAX + 1; break;
        }
        valid &= unwind_check(&bad, 1) == (change >= 6 ? UNWIND_ERROR_LIMIT : UNWIND_ERROR_INVALID);
        if (change >= 6)
        {
            uint8_t byte = 0x5a;
            uint32_t location = 0x12345678;
            UnwindOutput output = {
                .bytes = &byte,
                .capacity = 1,
                .size = 456,
                .locations = &location,
                .location_capacity = 1,
            };
            const UnwindOutput before = output;
            valid &= unwind_write(&bad, 1, &output) == UNWIND_ERROR_LIMIT && memcmp(&output, &before, sizeof(output)) == 0 && byte == 0x5a &&
                     location == 0x12345678;
        }
    }
    UnwindFunction inactive = unwind_test_description(0, 0);
    inactive.offsets[13] = 1;
    valid &= unwind_check(&inactive, 1) == UNWIND_ERROR_INVALID;
    // A frame pointer's rules: rbp its own push (RBP's bit clear), no allocation the CFA follows, 2n + 3 events.
    const UnwindFunction pointer = unwind_test_pointer_description(61);
    valid &= unwind_check(&pointer, 1) == UNWIND_OK;
    for (uint32_t change = 0; change < 6; change += 1)
    {
        UnwindFunction bad = pointer;
        switch (change)
        {
            case 0: bad.saved |= 2; break;
            case 1: bad.frame_size = 16; break;
            case 2: bad.pointer = 2; break;
            case 3: bad.event_count -= 1; break;
            case 4: bad.pointer = 0; break;
            case 5: bad.offsets[bad.event_count] = bad.size - 1; break;
        }
        valid &= unwind_check(&bad, 1) == UNWIND_ERROR_INVALID;
    }
    UnwindFunction fixed = unwind_test_description(61, 0);
    fixed.pointer = 1;
    valid &= unwind_check(&fixed, 1) == UNWIND_ERROR_INVALID;
    // Tail calls' events (#147): present exactly when counted, fewer than the bytes, in order between the prologue's last
    // and the epilogue's first, with a frame and with a frame pointer.
    for (uint32_t shape = 0; shape < 2; shape += 1)
    {
        uint32_t events[2 * 8];
        const UnwindFunction tailed = unwind_test_tail_description(45, shape == 0 ? 4096 : 0, shape != 0, 2, events);
        const uint32_t per = unwind_tail_events(&tailed);
        const uint32_t prologue = unwind_prologue_events(&tailed);
        valid &= unwind_check(&tailed, 1) == UNWIND_OK;
        for (uint32_t change = 0; change < 7; change += 1)
        {
            UnwindFunction bad = tailed;
            uint32_t moved[2 * 8];
            memcpy(moved, events, sizeof(moved));
            bad.tails = moved;
            switch (change)
            {
                case 0: bad.tails = 0; break;
                case 1: bad.tail_count = 0; break;
                case 2: bad.tail_count = bad.size; break;
                case 3: moved[0] = bad.offsets[prologue - 1]; break;
                case 4: moved[2 * per - 1] = bad.offsets[prologue]; break;
                case 5: moved[per] = moved[per - 1]; break;
                case 6: moved[1] = moved[0] - 1; break;
            }
            valid &= unwind_check(&bad, 1) == UNWIND_ERROR_INVALID;
        }
    }
    // An open function's (#177): its prologue's events alone, its tails' bound its size, and no epilogue's events past them.
    for (uint32_t shape = 0; shape < 2; shape += 1)
    {
        uint32_t events[2 * 8];
        const UnwindFunction opened = unwind_test_open_description(45, shape == 0 ? 4096 : 0, shape != 0, 2, events);
        const uint32_t prologue = unwind_prologue_events(&opened);
        valid &= unwind_check(&opened, 1) == UNWIND_OK;
        for (uint32_t change = 0; change < 4; change += 1)
        {
            UnwindFunction bad = opened;
            uint32_t moved[2 * 8];
            memcpy(moved, events, sizeof(moved));
            bad.tails = moved;
            switch (change)
            {
                case 0: bad.event_count += 1; bad.offsets[prologue] = bad.size - 1; break;
                case 1: bad.event_count -= 1; bad.offsets[prologue - 1] = 0; break;
                case 2: bad.offsets[prologue] = bad.size - 1; break;
                case 3: moved[2 * unwind_tail_events(&opened) - 1] = bad.size; break;
            }
            valid &= unwind_check(&bad, 1) == UNWIND_ERROR_INVALID;
        }
    }
    printf("unwind descriptor diagnostics, frame pointers', tail calls' and open functions' among them, and representability refusal: %s\n", valid ? "pass" : "FAIL");
    return valid;
}

static bool unwind_test_guards(void)
{
    const uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE);
    const uint64_t region = 4 * page;
    uint8_t* mapping = mmap(0, 6 * region, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    bool valid = mapping != MAP_FAILED;
    if (valid)
    {
        valid &= mprotect(mapping, region, PROT_READ | PROT_WRITE) == 0 && mprotect(mapping + 2 * region, region, PROT_READ | PROT_WRITE) == 0 &&
                 mprotect(mapping + 4 * region, region, PROT_READ | PROT_WRITE) == 0;
        static uint32_t tail_events[65][8];
        for (uint32_t count = 0; valid && count <= 65; count += 1)
        {
            UnwindFunction* functions = (UnwindFunction*)(mapping + region - count * sizeof(UnwindFunction));
            for (uint32_t i = 0; i < count; i += 1)
            {
                // Every third a frame pointer's, every fifth with a tail call and every seventh open, so that a batch's
                // last lanes are written in parts too.
                functions[i] = i % 7 == 6 ? unwind_test_open_description(i & 61, i % 2 != 0 ? 64 : 0, i % 3 == 2, 1, tail_events[i]) :
                               i % 5 == 4 ? unwind_test_tail_description(i & 61, i % 2 != 0 ? 64 : 0, i % 3 == 2, 1, tail_events[i]) :
                               i % 3 == 2 ? unwind_test_pointer_description(i & 61) : unwind_test_description(i & 63, i % 2 != 0 ? INT32_MAX : 0);
            }
            for (uint32_t way = 0; valid && way < 2; way += 1)
            {
                UnwindOutput output = {
                    .shared = way != 0,
                };
                const UnwindError measured = unwind_write(functions, count, &output);
                valid &= measured == (count == 0 ? UNWIND_OK : UNWIND_ERROR_CAPACITY) && output.size <= region;
                output.bytes = mapping + 3 * region - output.size;
                output.capacity = output.size;
                output.locations = (uint32_t*)(mapping + 5 * region - count * sizeof(uint32_t));
                output.location_capacity = count;
                valid &= unwind_write(functions, count, &output) == UNWIND_OK && unwind_test_decode(functions, count, &output);
            }
        }
        munmap(mapping, 6 * region);
    }
    printf("unwind emitters: guarded descriptor/byte/location tails 0..65, as pairs and with one CIE: %s\n", valid ? "pass" : "FAIL");
    return valid;
}

static bool unwind_test_terminal_rows(void)
{
    const EmissionFrameRow input[] = {
        { .offset = 0, .kind = EMISSION_FRAME_CFA_OFFSET, .value = 8 },
        { .offset = 1, .kind = EMISSION_FRAME_REMEMBER_STATE },
        { .offset = 1, .kind = EMISSION_FRAME_CFA_OFFSET, .value = 16 },
        { .offset = 2, .kind = EMISSION_FRAME_REMEMBER_STATE },
        { .offset = 2, .kind = EMISSION_FRAME_CFA_OFFSET, .value = 24 },
        { .offset = 2, .kind = EMISSION_FRAME_RESTORE_STATE },
        { .offset = 2, .kind = EMISSION_FRAME_REMEMBER_STATE },
        { .offset = 2, .kind = EMISSION_FRAME_CFA_OFFSET, .value = 32 },
        { .offset = 3, .kind = EMISSION_FRAME_RESTORE_STATE },
        { .offset = 3, .kind = EMISSION_FRAME_REMEMBER_STATE },
        { .offset = 4, .kind = EMISSION_FRAME_RESTORE_STATE },
    };
    const uint32_t count = BUSTER_ARRAY_LENGTH(input);
    EmissionFrameRow rows[BUSTER_ARRAY_LENGTH(input)];
    memcpy(rows, input, sizeof(input));
    bool valid = unwind_rows_canonical(0, 0, 0) == 0 && unwind_rows_canonical(rows, count, 0) == 0;
    memcpy(rows, input, sizeof(input));
    valid &= unwind_rows_canonical(rows, count, 5) == count && memcmp(rows, input, sizeof(rows)) == 0;

    // At size 3 both terminal restores count, even with a terminal remember between them. The inner pair at PC 2
    // survives. At size 4 the final restore removes only row 9, leaving the earlier unpaired remember in place.
    const uint8_t survivors[] = { 0, 2, 3, 4, 5, 7 };
    memcpy(rows, input, sizeof(input));
    valid &= unwind_rows_canonical(rows, count, 3) == BUSTER_ARRAY_LENGTH(survivors);
    for (uint32_t i = 0; i < BUSTER_ARRAY_LENGTH(survivors); i += 1)
    {
        valid &= memcmp(rows + i, input + survivors[i], sizeof(*rows)) == 0;
    }
    memcpy(rows, input, sizeof(input));
    valid &= unwind_rows_canonical(rows, count, 4) == 9 && memcmp(rows, input, 9 * sizeof(*rows)) == 0;

    // A restore without a prior remember is discarded at the end, but still reaches validation inside the function.
    memcpy(rows, input, sizeof(input));
    rows[1].kind = EMISSION_FRAME_RESTORE_STATE;
    const uint32_t kept = unwind_rows_canonical(rows, count, 3);
    UnwindFunction function;
    valid &= kept == 7 && rows[1].kind == EMISSION_FRAME_RESTORE_STATE && unwind_rows_function(rows, kept, 3, &function) == UNWIND_ERROR_INVALID;

    // The depth limit applies to the program that survives. All these adjacent remembers have terminal restores.
    const uint32_t depth = BUSTER_UNWIND_ROW_STATES + 1;
    EmissionFrameRow nested[2 * (BUSTER_UNWIND_ROW_STATES + 1) + 1];
    for (uint32_t i = 0; i < depth; i += 1)
    {
        nested[i] = (EmissionFrameRow){ .kind = EMISSION_FRAME_REMEMBER_STATE };
        nested[depth + 1 + i] = (EmissionFrameRow){ .offset = 1, .kind = EMISSION_FRAME_RESTORE_STATE };
    }
    nested[depth] = input[0];
    valid &= unwind_rows_canonical(nested, BUSTER_ARRAY_LENGTH(nested), 1) == 1 && memcmp(nested, input, sizeof(*nested)) == 0;
    printf("unwind terminal rows: nested states, tied offsets and unmatched restores: %s\n", valid ? "pass" : "FAIL");
    return valid;
}

static bool unwind_test_consumers(bool keep, const TestTool* perf);
static bool unwind_native_oracle_tests(void);

static int run_unwind_tests(int argc, char** argv)
{
    bool cross = false;
    bool keep = false;
    bool valid = true;
    for (int i = 0; i < argc; i += 1)
    {
        if (strcmp(argv[i], "--cross-check") == 0)
        {
            cross = true;
        }
        else if (strcmp(argv[i], "--keep") == 0)
        {
            keep = true;
        }
        else
        {
            valid = false;
        }
    }
    valid &= x86_encoder_initialize() && x86_semantics_initialize() && tier0_initialize() && unwind_initialize();
    if (valid)
    {
        valid &= unwind_test_emitters();
        valid &= unwind_test_parts();
        valid &= unwind_test_frameless_tails();
        valid &= unwind_test_compact();
        valid &= unwind_test_terminal_rows();
        valid &= unwind_test_diagnostics();
        valid &= unwind_test_guards();
        valid &= unwind_tier0_test();
        valid &= unwind_native_oracle_tests();
        if (cross)
        {
            // One probe for the three fixtures: perf is their only sampled consumer whose absence is a skip, and a
            // present perf that samples wrongly still fails.
            const TestTool perf = test_tool_probe("perf", "perf", 0, 0);
            valid &= unwind_test_consumers(keep, &perf);
        }
    }
    return valid ? 0 : 1;
}
