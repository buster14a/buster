// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Ordinary C integer promotion of unsigned bit-field values (#5582): widths 1, 3 and 31 promote to signed int,
// while width 32 remains unsigned int. The signed bit-field and ordinary unsigned object are controls.
// The last ten keep the promoted type where the value waits in the frame under pending operands, and where it is
// the value of an assignment to the field (#6287).
// The type of an assignment in an unevaluated operand stays the field's declared one.
// bitfield_promote_main.c prints every expression; the values suite compares them with clang.

struct BpFields
{
    unsigned int one : 1;
    unsigned int three : 3;
    unsigned int thirty_one : 31;
    unsigned int thirty_two : 32;
    int sfour : 4;
};

static struct BpFields bp = { 1u, 5u, 0x40000000u, 1u, -3 };
static unsigned int bp_unsigned = 5u;

void bp_values(long* longs, double* doubles)
{
    longs[0] = (long)(-bp.one);
    longs[1] = (long)(~bp.one);
    longs[2] = (long)(bp.one - 2);
    longs[3] = (bp.one - 2) < 0;
    longs[4] = bp.one > -1;
    longs[5] = bp.one < -1;
    longs[6] = (long)((bp.one - 2) / 2);
    doubles[0] = (double)(~bp.one);
    doubles[1] = (double)(bp.one - 2);

    longs[7] = (long)(-bp.three);
    longs[8] = (long)(~bp.three);
    longs[9] = (long)(bp.three - 6);
    longs[10] = (bp.three - 6) < 0;
    longs[11] = bp.three > -1;
    longs[12] = bp.three < -1;
    longs[13] = (long)((bp.three - 6) / 2);
    longs[14] = (long)(bp.three / -2);
    doubles[2] = (double)(-bp.three);
    doubles[3] = (double)(bp.three - 6);

    longs[15] = (long)(-bp.thirty_one);
    longs[16] = (long)(~bp.thirty_one);
    longs[17] = (long)(bp.thirty_one - 0x40000001);
    longs[18] = (bp.thirty_one - 0x40000001) < 0;
    longs[19] = bp.thirty_one > -1;
    longs[20] = bp.thirty_one < -1;
    longs[21] = (long)((bp.thirty_one - 0x40000001) / 2);
    longs[22] = (long)(bp.thirty_one / -2);
    doubles[4] = (double)(-bp.thirty_one);
    doubles[5] = (double)(~bp.thirty_one);

    longs[23] = (long)(-bp.thirty_two);
    longs[24] = (long)(~bp.thirty_two);
    longs[25] = (long)(bp.thirty_two - 2);
    longs[26] = (bp.thirty_two - 2) < 0;
    longs[27] = bp.thirty_two > -1;
    longs[28] = bp.thirty_two < -1;
    longs[29] = (long)((bp.thirty_two - 2) / 2);
    longs[30] = (long)((bp.thirty_two - 2) / -2);
    doubles[6] = (double)(-bp.thirty_two);
    doubles[7] = (double)(bp.thirty_two - 2);

    longs[31] = (long)(-bp.sfour);
    longs[32] = (long)(~bp.sfour);
    longs[33] = (long)(bp.sfour - 1);
    longs[34] = (bp.sfour - 1) < 0;
    longs[35] = bp.sfour > -1;
    longs[36] = bp.sfour < -1;
    longs[37] = (long)(bp.sfour / 2);
    longs[38] = (long)(bp.sfour / -2);
    doubles[8] = (double)bp.sfour;
    doubles[9] = (double)(bp.sfour - 1);

    longs[39] = (long)(-bp_unsigned);
    longs[40] = (long)(~bp_unsigned);
    longs[41] = (long)(bp_unsigned - 6);
    longs[42] = (bp_unsigned - 6) < 0;
    longs[43] = bp_unsigned > -1;
    longs[44] = bp_unsigned < -1;
    longs[45] = (long)((bp_unsigned - 6) / 2);
    longs[46] = (long)(bp_unsigned / -2);
    doubles[10] = (double)(-bp_unsigned);
    doubles[11] = (double)(bp_unsigned - 6);

    int a = 1;
    int b = 2;
    int c = 3;
    int d = 4;
    int e = 5;
    int m3 = -3;
    struct BpFields w = bp;
    longs[47] = e + (d + (c + (b + (a / (bp.three + (-6))))));
    longs[48] = e + (d + (c + (b + (m3 % (bp.one + 7)))));
    longs[49] = e + (d + (c + (b + ((bp.thirty_one - 0x40000001) / m3))));
    longs[50] = e + (d + (c + (b + ((bp.thirty_two - 2) / m3))));
    longs[51] = (w.three = 9) - 2;
    longs[52] = (w.three += 8) - 3;
    longs[53] = m3 / (w.thirty_one = 7);
    longs[54] = m3 / (w.thirty_one += a);
    longs[55] = m3 / (w.thirty_two = 7);
    longs[56] = e + (d + (c + (b + (m3 / (w.three -= b)))));

    longs[57] = _Generic((w.three = 1), int: 1, unsigned: 2, default: 3);
    longs[58] = _Generic((w.three += 1), int: 1, unsigned: 2, default: 3);
    longs[59] = _Generic((w.sfour = 1), int: 1, unsigned: 2, default: 3);
    longs[60] = _Generic((w.sfour -= 1), int: 1, unsigned: 2, default: 3);
    longs[61] = _Generic((w.thirty_two = 1), int: 1, unsigned: 2, default: 3);
    longs[62] = _Generic((w.thirty_two += 1), int: 1, unsigned: 2, default: 3);
    longs[63] = (long)(sizeof(w.three = 1) * 10 + sizeof(w.thirty_two += 1));
}
