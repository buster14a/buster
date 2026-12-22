// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Spelled literals restored in batches (#5704). wf_restore_spelled_ints_range gathers a tile's WF_TOK_SPELL tokens
// (#5448: hex, leading-zero octal and binary constants, nonnegative plain and L character constants) into 64-entry
// buffers, and wf_spell_decode_batch decodes them eight at a time, sending the shapes it does not take (escapes, octal,
// binary, multi-character and L constants, hex of nine or more digits) to wf_pp_spell_lit_value_cold lane by lane.
// sb_carry holds 100 spelled literals in a row: at the default tile target its batch passes 64 entries and carries the
// rest into the next batch, with cold shapes on both sides of the flush and three chunks of fast lanes alone. The unit
// holds 133 spelled literals, so its last batch is a partial chunk of five, fast and cold lanes mixed, whose last
// literal is the last byte of spell_batch_tail.h (no newline follows it): the decode's loads run into the zero padding
// after the file. The values suite also compiles the unit at every tile target from 16 to 80: the first tile then ends after
// 6 to 40 of the literals, and the walks' last chunks hold every number of lanes from one to eight.

const int sb_carry[] = {
    0x1, 'a', '\n', 0xA, 0Xb, ' ', 0x7f, 017,
    0X80, '~', 0xfff, 0x1000, '\t', '"', 0xBeEf, 0x10000,
    '0', 0xfffff, 0x123456, '?', 0xABCDEF0, 0x7fffffff, 'Z', 0x0,
    0x00000001, '#', 0X7FFFFFFF, 0x2, 0xc0, '_', 0x5a5a5a5, 0x00ff,
    '}', 0xF, 0x8000000, 'm', 0x40000000, 0x0000000, 0x1, 'a',
    0xA, 0Xb, 0b101, ' ', 0x7f, 'ab', 0X80, '~',
    L'a', 0xfff, 0x1000, 00, '"', 0xBeEf, '\\', 0x10000,
    '0', 0x000000001, 0xfffff, 0x123456, '\'', '?', 0xABCDEF0, 0777,
    0x7fffffff, 'Z', '\x41', 0x0, 0x00000001, 0B11, '#', 0X7FFFFFFF,
    L'\n', 0x2, 0xc0, '\101', '_', 0x5a5a5a5, 07, 0x00ff,
    '\0', '}', 0xF, 0x8000000, 'm', 0x40000000, 0x0000000, 0x0000000000002a,
    0x1, 'a', 0xA, 0Xb, ' ', 0x7f, 010, 0X80,
    '~', 0xfff, 0x1000, '"',
};
const unsigned long sb_carry_count = sizeof(sb_carry) / sizeof(sb_carry[0]);

int sb_pick(int i)
{
    int r = 0x7FFFFFFF;
    switch (i)
    {
    case 0x0: r = 0x10 + 'a'; break;
    case 01: r = '\n' * 0X3; break;
    case 0x2: r = 017 - 0b11; break;
    case 03: r = 'ab' ^ 0x7fffffff; break;
    case 0x4: r = L'z' + 0x000000001; break;
    case 05: r = '\\' | 0xF0; break;
    case 'a': r = 0x0000000000002a; break;
    }
    return r;
}

unsigned sb_local(void)
{
    const int local[] = { 0x3, '\t', 0x5, 07, 'x', 0x7ffffff0 };
    unsigned sum = 0u;
    for (unsigned long k = 0; k < sizeof(local) / sizeof(local[0]); k += 1)
    {
        sum = sum * 31u + (unsigned)local[k];
    }
    return sum;
}

const int sb_tail[] = {
#include "spell_batch_tail.h"
};
const unsigned long sb_tail_count = sizeof(sb_tail) / sizeof(sb_tail[0]);
