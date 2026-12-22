// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Expressions as deep as the expression evaluator's stacks hold (#5437): 63 conditional operator terms,
// GNU ?: terms, nested && and || operands, assignment targets and unary operators, and 15 nested casts. The
// conditional, GNU ?: and assignment chains past 32 terms used to compile to the wrong registers; the values suite's
// refusal cases cover one more of each.
// Every result must match clang's.
int ed_g[63];
int ed_a[63];

int ed_tern(void)
{
    return ed_g[0] ? 1 : ed_g[1] ? 4 : ed_g[2] ? 7 : ed_g[3] ? 10 : ed_g[4] ? 13 : ed_g[5] ? 16 :
           ed_g[6] ? 19 : ed_g[7] ? 22 : ed_g[8] ? 25 : ed_g[9] ? 28 : ed_g[10] ? 31 : ed_g[11] ? 34 :
           ed_g[12] ? 37 : ed_g[13] ? 40 : ed_g[14] ? 43 : ed_g[15] ? 46 : ed_g[16] ? 49 : ed_g[17] ? 52 :
           ed_g[18] ? 55 : ed_g[19] ? 58 : ed_g[20] ? 61 : ed_g[21] ? 64 : ed_g[22] ? 67 : ed_g[23] ? 70 :
           ed_g[24] ? 73 : ed_g[25] ? 76 : ed_g[26] ? 79 : ed_g[27] ? 82 : ed_g[28] ? 85 : ed_g[29] ? 88 :
           ed_g[30] ? 91 : ed_g[31] ? 94 : ed_g[32] ? 97 : ed_g[33] ? 100 : ed_g[34] ? 103 : ed_g[35] ? 106 :
           ed_g[36] ? 109 : ed_g[37] ? 112 : ed_g[38] ? 115 : ed_g[39] ? 118 : ed_g[40] ? 121 : ed_g[41] ? 124 :
           ed_g[42] ? 127 : ed_g[43] ? 130 : ed_g[44] ? 133 : ed_g[45] ? 136 : ed_g[46] ? 139 : ed_g[47] ? 142 :
           ed_g[48] ? 145 : ed_g[49] ? 148 : ed_g[50] ? 151 : ed_g[51] ? 154 : ed_g[52] ? 157 : ed_g[53] ? 160 :
           ed_g[54] ? 163 : ed_g[55] ? 166 : ed_g[56] ? 169 : ed_g[57] ? 172 : ed_g[58] ? 175 : ed_g[59] ? 178 :
           ed_g[60] ? 181 : ed_g[61] ? 184 : ed_g[62] ? 187 : 999;
}

int ed_gnu(void)
{
    return ed_g[0] ?: ed_g[1] ?: ed_g[2] ?: ed_g[3] ?: ed_g[4] ?: ed_g[5] ?: ed_g[6] ?: ed_g[7] ?:
           ed_g[8] ?: ed_g[9] ?: ed_g[10] ?: ed_g[11] ?: ed_g[12] ?: ed_g[13] ?: ed_g[14] ?: ed_g[15] ?:
           ed_g[16] ?: ed_g[17] ?: ed_g[18] ?: ed_g[19] ?: ed_g[20] ?: ed_g[21] ?: ed_g[22] ?: ed_g[23] ?:
           ed_g[24] ?: ed_g[25] ?: ed_g[26] ?: ed_g[27] ?: ed_g[28] ?: ed_g[29] ?: ed_g[30] ?: ed_g[31] ?:
           ed_g[32] ?: ed_g[33] ?: ed_g[34] ?: ed_g[35] ?: ed_g[36] ?: ed_g[37] ?: ed_g[38] ?: ed_g[39] ?:
           ed_g[40] ?: ed_g[41] ?: ed_g[42] ?: ed_g[43] ?: ed_g[44] ?: ed_g[45] ?: ed_g[46] ?: ed_g[47] ?:
           ed_g[48] ?: ed_g[49] ?: ed_g[50] ?: ed_g[51] ?: ed_g[52] ?: ed_g[53] ?: ed_g[54] ?: ed_g[55] ?:
           ed_g[56] ?: ed_g[57] ?: ed_g[58] ?: ed_g[59] ?: ed_g[60] ?: ed_g[61] ?: ed_g[62] ?: 999;
}

int ed_andor(void)
{
    return ed_g[0] && ( ed_g[1] || ( ed_g[2] && ( ed_g[3] || ( ed_g[4] && ( ed_g[5] || ( ed_g[6] && ( ed_g[7] || (
           ed_g[8] && ( ed_g[9] || ( ed_g[10] && ( ed_g[11] || ( ed_g[12] && ( ed_g[13] || ( ed_g[14] && ( ed_g[15] || (
           ed_g[16] && ( ed_g[17] || ( ed_g[18] && ( ed_g[19] || ( ed_g[20] && ( ed_g[21] || ( ed_g[22] && ( ed_g[23] || (
           ed_g[24] && ( ed_g[25] || ( ed_g[26] && ( ed_g[27] || ( ed_g[28] && ( ed_g[29] || ( ed_g[30] && ( ed_g[31] || (
           ed_g[32] && ( ed_g[33] || ( ed_g[34] && ( ed_g[35] || ( ed_g[36] && ( ed_g[37] || ( ed_g[38] && ( ed_g[39] || (
           ed_g[40] && ( ed_g[41] || ( ed_g[42] && ( ed_g[43] || ( ed_g[44] && ( ed_g[45] || ( ed_g[46] && ( ed_g[47] || (
           ed_g[48] && ( ed_g[49] || ( ed_g[50] && ( ed_g[51] || ( ed_g[52] && ( ed_g[53] || ( ed_g[54] && ( ed_g[55] || (
           ed_g[56] && ( ed_g[57] || ( ed_g[58] && ( ed_g[59] || ( ed_g[60] && ( ed_g[61] || ( ed_g[62] && ( 1
           )))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))));
}

int ed_assign(int v)
{
    return ed_a[0] = ed_a[1] = ed_a[2] = ed_a[3] = ed_a[4] = ed_a[5] = ed_a[6] = ed_a[7] =
           ed_a[8] = ed_a[9] = ed_a[10] = ed_a[11] = ed_a[12] = ed_a[13] = ed_a[14] = ed_a[15] =
           ed_a[16] = ed_a[17] = ed_a[18] = ed_a[19] = ed_a[20] = ed_a[21] = ed_a[22] = ed_a[23] =
           ed_a[24] = ed_a[25] = ed_a[26] = ed_a[27] = ed_a[28] = ed_a[29] = ed_a[30] = ed_a[31] =
           ed_a[32] = ed_a[33] = ed_a[34] = ed_a[35] = ed_a[36] = ed_a[37] = ed_a[38] = ed_a[39] =
           ed_a[40] = ed_a[41] = ed_a[42] = ed_a[43] = ed_a[44] = ed_a[45] = ed_a[46] = ed_a[47] =
           ed_a[48] = ed_a[49] = ed_a[50] = ed_a[51] = ed_a[52] = ed_a[53] = ed_a[54] = ed_a[55] =
           ed_a[56] = ed_a[57] = ed_a[58] = ed_a[59] = ed_a[60] = ed_a[61] = ed_a[62] = v;
}

int ed_unary(int x)
{
    return - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - ~ - x;
}

int ed_cast(int x)
{
    return (int)(int)(int)(int)(int)(int)(int)(int)(int)(int)(int)(int)(int)(int)(signed char)x;
}
