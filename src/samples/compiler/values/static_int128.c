// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Static initializers with a 128-bit operand or object (#6011): every operation and conversion has its own type (C17 6.6p11),
// so nothing may pass through 64 bits. static_int128_main.c prints the objects' bytes, which wide_objects lists.
typedef __int128 S;
typedef unsigned __int128 U;
typedef _Bool b1;

struct Object
{
    const char* name;
    const void* data;
    unsigned long size;
    unsigned long step; // the bytes from one element to the next, or 0
};

struct Row
{
    int k;
    S v;
};

#define P64 ((S)1 << 64)
#define BIG ((((S)0x123456789abcdef << 64) | 0xfedcba9876543210))
#define TOP ((U)1 << 127)
#define ULONG 0xFFFFFFFFFFFFFFFFul

// Each operator on two signed operands, on a signed and an unsigned one, and on one 128-bit and one narrower operand to
// either side.
#define SIGNED(OP) \
    P64 OP 3, BIG OP P64, -BIG OP 1000003, -BIG OP -P64, (S)-1 OP 7, BIG OP ULONG, ULONG OP BIG, -5 OP P64, (S)ULONG OP 4294967295u, 'a' OP (S)-3
#define UNSIGNED(OP) \
    TOP OP 3, ~(U)0 OP BIG, TOP OP P64, (U)5 OP -1, -1 OP TOP, (U)BIG OP ULONG, ULONG OP TOP, (U)7 OP ~(U)0, -BIG OP (U)3
#define SHIFTS(OP) \
    (S)5 OP 0, (S)5 OP 3, BIG OP 1, (U)BIG OP 63ul, (S)9 OP (S)100, TOP OP (U)2, ~(U)0 OP 64, ~(U)0 OP 127, 1000000 OP (S)3, ULONG OP (U)9

const S s_add[] = { SIGNED(+) };
const S s_sub[] = { SIGNED(-) };
const S s_mul[] = { P64 * 3, -P64 * 1000003, (S)ULONG * 0x7fffffffffffffff, (S)-1 * 7, 'a' * (S)-3, 12345678901234567 * (S)-76543210987654321 };
const S s_div[] = { SIGNED(/) };
const S s_mod[] = { SIGNED(%) };
const S s_and[] = { SIGNED(&) };
const S s_or[] = { SIGNED(|) };
const S s_xor[] = { SIGNED(^) };
const U u_add[] = { UNSIGNED(+) };
const U u_sub[] = { UNSIGNED(-) };
const U u_mul[] = { UNSIGNED(*) };
const U u_div[] = { UNSIGNED(/) };
const U u_mod[] = { UNSIGNED(%) };
const U u_and[] = { UNSIGNED(&) };
const U u_or[] = { UNSIGNED(|) };
const U u_xor[] = { UNSIGNED(^) };
const U shl[] = { SHIFTS(<<) };
const S shr[] = { SHIFTS(>>), -BIG >> 1, -BIG >> 64, (S)-1 >> 127 };
const int less[] = { SIGNED(<), UNSIGNED(<) };
const int less_equal[] = { SIGNED(<=), UNSIGNED(<=), BIG <= BIG, TOP <= TOP };
const int greater[] = { SIGNED(>), UNSIGNED(>), BIG > BIG, TOP > TOP };
const int greater_equal[] = { SIGNED(>=), UNSIGNED(>=), BIG >= BIG };
const int equal[] = { SIGNED(==), UNSIGNED(==), P64 == 0, (S)-1 == ~(U)0, (S)-1 == ULONG };
const int not_equal[] = { SIGNED(!=), UNSIGNED(!=), P64 != 0, (S)-1 != ~(U)0, (S)ULONG != ULONG };
const int logical[] = { P64 && 1, 0 && P64, P64 || 0, (S)0 || 0, !P64, !(U)0, !!TOP, P64 ? 3 : 4, (P64 << 1) - P64 * 2 ? 3 : 4 };
const S unary[] = { -P64, +BIG, ~BIG, ~(S)0, -(S)ULONG, -TOP, ~TOP, - -BIG };
const S selected[] = { 1 ? -1 : (S)0, 1 ? -1 : (U)0, 0 ? P64 : ULONG, 1 ? P64 : 1, P64 ?: 7, (S)0 ?: 7, 1 ? 4294967295u : (S)1, 0 ? 1.5 : 2 };

// Values of narrower types in 128-bit objects, and back.
const S from_narrow[] = { -1, ULONG, 0x8000000000000000ul, 4294967295u, 'a', -2147483647 - 1, sizeof(S), "abc"[1], (signed char)200, 1 < 2 };
const U from_narrow_unsigned[] = { -1, ULONG, 4294967295u, (short)-2, (b1)P64 };
const long to_long[] = { BIG, P64 / 2 - 1, (long)(BIG >> 60), P64 / (P64 >> 50), -P64 >> 63 };
const int to_int[] = { (int)BIG, P64 >> 60, (S)5 << 64 >> 63, (int)(BIG >> 64) };
const unsigned char to_byte[] = { (unsigned char)(BIG >> 4), P64 >> 60, (unsigned char)(BIG >> 100) };
const b1 to_bool[] = { P64, TOP, (S)0, (b1)P64, P64 - P64, P64 != 0 };

// Floating values: each rounds once, and a 128-bit integer has more bits than a long double.
const S from_floating[] = { 1e30, -1e30, 1e19, 1.5L, (S)1e25 * 3, (S)2.5 + P64, -0.75, 0x1p126f, 1.5 < 2, (S)1e10f };
const U from_floating_unsigned[] = { 3e38, 0x1p127, 1e19L, 0.5 };
const float to_float[] = { -((S)1 << 90), P64 + ((S)1 << 40) + 1, BIG, TOP, (S)16777217, P64 * 1.5f, (float)P64 };
const double to_double[] = { P64 << 36, ~(U)0, BIG, ((S)1 << 100) + ((S)1 << 47) + 1, P64 * 1.5, -BIG, (U)BIG / 3, 1 ? BIG : 1.5, (S)ULONG + 0.5 };
const long double to_long_double[] = { TOP + P64, BIG, ~(U)0, -BIG, TOP + ((U)1 << 63) + 1 };
const __float128 to_float128[] = { TOP + 1, BIG, ~(U)0, -BIG };
const _Complex double to_complex = P64 << 16;

// Objects: members, designators, elements without braces, unions, bit-fields, thread-local and block-scope ones.
const S array[8] = { ULONG, [5] = BIG, -3, [2] = P64 };
const struct Row rows[] = { { 1, ULONG }, { 2, BIG }, { 3, -4 }, { .v = ULONG, .k = 4 } };
const struct Row flat[2] = { 5, ULONG, 6, P64 };
const union
{
    S s;
    double d;
} wide_union = { 0x8000000000000000ul };
const struct
{
    long low : 40;
    unsigned high : 9;
} fields = { P64 >> 30, BIG >> 60 };
const S grouped = _Generic((S)1, S: (S)1 << 77, default: 2);
_Thread_local S thread = (S)9 << 66;
static int targets[8];
int* const pointers[] = { &targets[(S)3], targets + (P64 << 1) / P64, &targets[7] - (U)2 };

#define LIST(NAME) { #NAME, NAME, sizeof(NAME), sizeof(NAME[0]) }
#define ONE(NAME) { #NAME, &NAME, sizeof(NAME), 0 }
const struct Object wide_objects[] = {
    LIST(s_add), LIST(s_sub), LIST(s_mul), LIST(s_div), LIST(s_mod), LIST(s_and), LIST(s_or), LIST(s_xor),
    LIST(u_add), LIST(u_sub), LIST(u_mul), LIST(u_div), LIST(u_mod), LIST(u_and), LIST(u_or), LIST(u_xor),
    LIST(shl), LIST(shr), LIST(less), LIST(less_equal), LIST(greater), LIST(greater_equal), LIST(equal), LIST(not_equal),
    LIST(logical), LIST(unary), LIST(selected), LIST(from_narrow), LIST(from_narrow_unsigned), LIST(to_long), LIST(to_int),
    LIST(to_byte), LIST(to_bool), LIST(from_floating), LIST(from_floating_unsigned), LIST(to_float), LIST(to_double),
    LIST(to_long_double), LIST(to_float128), ONE(to_complex), LIST(array), ONE(rows[0].v), ONE(rows[1].v), ONE(rows[2].v),
    ONE(rows[3].v), ONE(flat[0].v), ONE(flat[1].v), ONE(flat[1].k), ONE(wide_union), ONE(fields), ONE(grouped),
};
const int wide_object_count = sizeof(wide_objects) / sizeof(wide_objects[0]);

const S* block_objects(int which)
{
    static const S list[] = { ULONG, (S)7 << 65, 1e30 };
    static _Thread_local S own = -((S)3 << 70);
    const S* result = &list[which & 3];
    if (which == 3)
    {
        result = &own;
    }
    return result;
}

const S* thread_object(void)
{
    return &thread;
}

long pointer_index(int which)
{
    return pointers[which] - targets;
}
