// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// File-scope initializers longer than a tile (#5453): the engine lowers such an initializer across tiles, and where
// one tile's part stops, two or three braces are still open. The next tile's brace depths must start there, not at
// 0: from 0 they wrapped below zero when the initializer closed, and the next `{` read as 255 levels deep. Each table
// is followed by functions with nested blocks and by another braced initializer, which must lower at their true depth.
// The rows come from macros, so each table is one long run of expanded tokens; at some of the values suite's tile targets
// (40 and 80 among them) the engine stops inside one.

#include <stdint.h>

typedef struct SdPair
{
    int32_t a;
    int32_t b;
} SdPair;

typedef struct SdRow
{
    int32_t tag;
    SdPair cells[64];
} SdRow;

#define SD_E(r, k) { r, k }
#define SD_R8(r, k) SD_E(r, k), SD_E(r, k + 1), SD_E(r, k + 2), SD_E(r, k + 3), SD_E(r, k + 4), SD_E(r, k + 5), SD_E(r, k + 6), SD_E(r, k + 7)
#define SD_R64(r) SD_R8(r, 0), SD_R8(r, 8), SD_R8(r, 16), SD_R8(r, 24), SD_R8(r, 32), SD_R8(r, 40), SD_R8(r, 48), SD_R8(r, 56)
#define SD_ROW(r) { SD_R64(r), SD_R64(r + 1), SD_R64(r + 2), SD_R64(r + 3) }
#define SD_TROW(r) { r * 7, { SD_R64(r) } }

const SdPair sd_grid[][256] = {
    SD_ROW(0), SD_ROW(4), SD_ROW(8), SD_ROW(12), SD_ROW(16), SD_ROW(20), SD_ROW(24), SD_ROW(28),
    SD_ROW(32), SD_ROW(36), SD_ROW(40), SD_ROW(44), SD_ROW(48), SD_ROW(52), SD_ROW(56), SD_ROW(60),
    SD_ROW(64), SD_ROW(68), SD_ROW(72), SD_ROW(76), SD_ROW(80), SD_ROW(84), SD_ROW(88), SD_ROW(92),
    SD_ROW(96), SD_ROW(100), SD_ROW(104), SD_ROW(108), SD_ROW(112), SD_ROW(116), SD_ROW(120), SD_ROW(124),
};

int32_t sd_grid_sum(int32_t row)
{
    int32_t sum = 0;
    if (row >= 0)
    {
        for (int32_t i = 0; i < 256; i += 1)
        {
            if ((i & 1) == 0)
            {
                sum += sd_grid[row][i].a * 1000 + sd_grid[row][i].b;
            }
            else
            {
                sum -= sd_grid[row][i].b;
            }
        }
    }
    return sum;
}

static const SdRow sd_rows[] = {
    SD_TROW(0), SD_TROW(1), SD_TROW(2), SD_TROW(3), SD_TROW(4), SD_TROW(5), SD_TROW(6), SD_TROW(7),
    SD_TROW(8), SD_TROW(9), SD_TROW(10), SD_TROW(11), SD_TROW(12), SD_TROW(13), SD_TROW(14), SD_TROW(15),
    SD_TROW(16), SD_TROW(17), SD_TROW(18), SD_TROW(19), SD_TROW(20), SD_TROW(21), SD_TROW(22), SD_TROW(23),
    SD_TROW(24), SD_TROW(25), SD_TROW(26), SD_TROW(27), SD_TROW(28), SD_TROW(29), SD_TROW(30), SD_TROW(31),
    SD_TROW(32), SD_TROW(33), SD_TROW(34), SD_TROW(35), SD_TROW(36), SD_TROW(37), SD_TROW(38), SD_TROW(39),
    SD_TROW(40), SD_TROW(41), SD_TROW(42), SD_TROW(43), SD_TROW(44), SD_TROW(45), SD_TROW(46), SD_TROW(47),
    SD_TROW(48), SD_TROW(49), SD_TROW(50), SD_TROW(51), SD_TROW(52), SD_TROW(53), SD_TROW(54), SD_TROW(55),
    SD_TROW(56), SD_TROW(57), SD_TROW(58), SD_TROW(59), SD_TROW(60), SD_TROW(61), SD_TROW(62), SD_TROW(63),
};

const int32_t sd_after[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };

int32_t sd_rows_sum(int32_t row)
{
    int32_t sum = sd_rows[row].tag;
    {
        {
            for (int32_t i = 0; i < 64; i += 1)
            {
                sum += sd_rows[row].cells[i].a * 3 + sd_rows[row].cells[i].b;
            }
        }
    }
    return sum + sd_after[row & 1][row % 3];
}

uint32_t sd_sizes(void)
{
    return (uint32_t)(sizeof(sd_grid) / sizeof(sd_grid[0])) * 1000u + (uint32_t)(sizeof(sd_rows) / sizeof(sd_rows[0]));
}
