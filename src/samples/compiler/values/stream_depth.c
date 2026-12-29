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

// Declarators before, between and after tile-spanning initializers (#6458): each table is >55k tokens (past the
// default 49,152-token tile target), on many lines so the lexer streams across tiles.
static const SdPair sd_lead = { 9, 10 }, sd_multi_a[][256] = {
    SD_ROW(0),
    SD_ROW(4),
    SD_ROW(8),
    SD_ROW(12),
    SD_ROW(16),
    SD_ROW(20),
    SD_ROW(24),
    SD_ROW(28),
    SD_ROW(32),
    SD_ROW(36),
    SD_ROW(40),
    SD_ROW(44),
    SD_ROW(48),
    SD_ROW(52),
    SD_ROW(56),
    SD_ROW(60),
    SD_ROW(64),
    SD_ROW(68),
    SD_ROW(72),
    SD_ROW(76),
    SD_ROW(80),
    SD_ROW(84),
    SD_ROW(88),
    SD_ROW(92),
    SD_ROW(96),
    SD_ROW(100),
    SD_ROW(104),
    SD_ROW(108),
    SD_ROW(112),
    SD_ROW(116),
    SD_ROW(120),
    SD_ROW(124),
    SD_ROW(128),
    SD_ROW(132),
    SD_ROW(136),
    SD_ROW(140),
}, sd_mid = { 11, 12 }, sd_multi_b[][256] = {
    SD_ROW(1),
    SD_ROW(5),
    SD_ROW(9),
    SD_ROW(13),
    SD_ROW(17),
    SD_ROW(21),
    SD_ROW(25),
    SD_ROW(29),
    SD_ROW(33),
    SD_ROW(37),
    SD_ROW(41),
    SD_ROW(45),
    SD_ROW(49),
    SD_ROW(53),
    SD_ROW(57),
    SD_ROW(61),
    SD_ROW(65),
    SD_ROW(69),
    SD_ROW(73),
    SD_ROW(77),
    SD_ROW(81),
    SD_ROW(85),
    SD_ROW(89),
    SD_ROW(93),
    SD_ROW(97),
    SD_ROW(101),
    SD_ROW(105),
    SD_ROW(109),
    SD_ROW(113),
    SD_ROW(117),
    SD_ROW(121),
    SD_ROW(125),
    SD_ROW(129),
    SD_ROW(133),
    SD_ROW(137),
    SD_ROW(141),
}, *sd_tail_ptr = &sd_multi_b[35][255], sd_tail = { 13, 14 };

#define SD_V8(x) (x), (x) + 1, (x) + 2, (x) + 3, (x) + 4, (x) + 5, (x) + 6, (x) + 7
#define SD_V64(x) SD_V8(x), SD_V8((x) + 8), SD_V8((x) + 16), SD_V8((x) + 24), SD_V8((x) + 32), SD_V8((x) + 40), SD_V8((x) + 48), SD_V8((x) + 56)
#define SD_V256(x) SD_V64(x), SD_V64((x) + 64), SD_V64((x) + 128), SD_V64((x) + 192)

// Streamed multi-declarator declaration with __typeof__(volatile int) (#6458 + #6940) and conditional commas.
__typeof__(volatile int) sd_vol_a[] = {
    SD_V256(0), SD_V256(256), SD_V256(512), SD_V256(768),
    SD_V256(1024), SD_V256(1280), SD_V256(1536), SD_V256(1792),
    SD_V256(2048), SD_V256(2304), SD_V256(2560), SD_V256(2816),
    SD_V256(3072), SD_V256(3328), SD_V256(3584), SD_V256(3840),
    SD_V256(4096), SD_V256(4352), SD_V256(4608), SD_V256(4864),
    SD_V256(5120), SD_V256(5376), SD_V256(5632), SD_V256(5888),
    SD_V256(6144), SD_V256(6400), SD_V256(6656), SD_V256(6912),
    SD_V256(7168), SD_V256(7424), SD_V256(7680), SD_V256(7936),
    SD_V256(8192), SD_V256(8448), SD_V256(8704), SD_V256(8960),
    SD_V256(9216), SD_V256(9472), SD_V256(9728), SD_V256(9984),
    SD_V256(10240), SD_V256(10496), SD_V256(10752), SD_V256(11008),
    SD_V256(11264), SD_V256(11520), SD_V256(11776), SD_V256(12032),
    SD_V256(12288), SD_V256(12544), SD_V256(12800), SD_V256(13056),
    SD_V256(13312), SD_V256(13568), SD_V256(13824), SD_V256(14080),
    SD_V256(14336), SD_V256(14592), SD_V256(14848), SD_V256(15104),
    SD_V256(15360), SD_V256(15616), SD_V256(15872), SD_V256(16128),
}, sd_vol_b = 7;

static int sd_cond_a = 1 ? 10, 20 : 30, sd_cond_arr[] = {
    SD_V256(1), SD_V256(257), SD_V256(513), SD_V256(769),
    SD_V256(1025), SD_V256(1281), SD_V256(1537), SD_V256(1793),
    SD_V256(2049), SD_V256(2305), SD_V256(2561), SD_V256(2817),
    SD_V256(3073), SD_V256(3329), SD_V256(3585), SD_V256(3841),
    SD_V256(4097), SD_V256(4353), SD_V256(4609), SD_V256(4865),
    SD_V256(5121), SD_V256(5377), SD_V256(5633), SD_V256(5889),
    SD_V256(6145), SD_V256(6401), SD_V256(6657), SD_V256(6913),
    SD_V256(7169), SD_V256(7425), SD_V256(7681), SD_V256(7937),
    SD_V256(8193), SD_V256(8449), SD_V256(8705), SD_V256(8961),
    SD_V256(9217), SD_V256(9473), SD_V256(9729), SD_V256(9985),
    SD_V256(10241), SD_V256(10497), SD_V256(10753), SD_V256(11009),
    SD_V256(11265), SD_V256(11521), SD_V256(11777), SD_V256(12033),
    SD_V256(12289), SD_V256(12545), SD_V256(12801), SD_V256(13057),
    SD_V256(13313), SD_V256(13569), SD_V256(13825), SD_V256(14081),
    SD_V256(14337), SD_V256(14593), SD_V256(14849), SD_V256(15105),
    SD_V256(15361), SD_V256(15617), SD_V256(15873), SD_V256(16129),
}, sd_cond_b = 0 ? 40, 50 : 60;

int32_t sd_vol_read(void)
{
    int32_t r = sd_vol_a[0] + sd_vol_a[0];
    r += sd_vol_b + sd_vol_b;
    return r;
}

int32_t sd_multi_check(void)
{
    return sd_lead.a * 100000 + sd_lead.b * 10000 + sd_mid.a * 1000 + sd_mid.b * 100 + sd_tail.a * 10 + sd_tail.b +
           sd_multi_a[0][0].a + sd_multi_a[35][255].a * 7 + sd_multi_a[35][255].b + sd_tail_ptr->a * 11 + sd_tail_ptr->b +
           (int32_t)(sizeof(sd_multi_a) / sizeof(sd_multi_a[0])) * 13 + (int32_t)(sizeof(sd_multi_b) / sizeof(sd_multi_b[0])) * 17 +
           sd_vol_a[16383] + sd_vol_read() + sd_cond_a + sd_cond_arr[16383] + sd_cond_b;
}
