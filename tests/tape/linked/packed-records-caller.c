// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4696, #4697: this caller is cross-linked with the other compiler's callee.

#include "packed-records.h"

_Static_assert(sizeof(struct ZeroInt) == 5 && __builtin_offsetof(struct ZeroInt, d) == 4 && _Alignof(struct ZeroInt) == 1, "a zero-width int in a packed record");
_Static_assert(sizeof(struct ZeroLong) == 9 && __builtin_offsetof(struct ZeroLong, d) == 8 && _Alignof(struct ZeroLong) == 1, "a zero-width long in a packed record");
_Static_assert(sizeof(struct ZeroMiddle) == 19 && __builtin_offsetof(struct ZeroMiddle, m2) == 15, "a zero-width field between packed bit-fields");
_Static_assert(sizeof(struct ZeroShort) == 3, "a zero-width short between packed bit-fields");
_Static_assert(sizeof(struct ZeroPragma) == 5 && __builtin_offsetof(struct ZeroPragma, d) == 4, "a zero-width int under #pragma pack(1)");
_Static_assert(sizeof(struct ShortsPack2) == 10 && __builtin_offsetof(struct ShortsPack2, m1) == 6, "a #pragma pack(2) record at 6");
_Static_assert(sizeof(struct CharPacked) == 5 && sizeof(struct ShortPacked) == 16 && sizeof(struct IntPacked) == 8, "packed ints inside");
_Static_assert(sizeof(struct ShortTwoShorts) == 10 && __builtin_offsetof(struct ShortTwoShorts, m) == 2, "a record holding a packed one at 2");
_Static_assert(sizeof(struct BitsPackedDouble) == 16 && __builtin_offsetof(struct BitsPackedDouble, m1) == 3, "a packed double at 3");
_Static_assert(sizeof(struct IntPackedUnion) == 12 && sizeof(struct PackedArray) == 10, "a packed union at 4, packed ints at 1 and 5");

int main(void)
{
    long errors = 0;
    struct ShortsPack2 shorts = { 1, 2, 3, { 4 } };
    struct CharPacked char_packed = { 1, { 6 } };
    struct ShortPacked short_packed = { 1, { 7 }, 8 };
    struct IntPacked int_packed = { 1, { 9 } };
    struct TwoShortsPacked two_shorts = { 1, 2, { 3 } };
    struct ShortTwoShorts short_two_shorts = { 1, { 2, 3, { 4 } } };
    struct BitsPackedDouble bits = { 1, 2, { 3.0 }, { 4 } };
    struct IntPackedUnion packed_union = { 5, { 6.0 } };
    struct PackedArray packed_array = { 1, { { 2 }, { 3 } }, 4 };
    errors += give_shorts_pack2(5).m1.m0 != 6;
    errors += take_shorts_pack2(shorts, 10) != 20;
    errors += take_char_packed(char_packed, 10) != 17;
    errors += take_short_packed(short_packed, 10) != 26;
    errors += take_int_packed(int_packed, 10) != 20;
    errors += take_two_shorts_packed(two_shorts, 10) != 16;
    errors += take_short_two_shorts(short_two_shorts, 10) != 20;
    errors += take_bits_packed_double(bits, 10) != 20;
    errors += take_int_packed_union(packed_union, 10) != 21;
    errors += take_packed_array(packed_array, 10) != 20;
    struct CharPacked given = give_char_packed(3);
    errors += (given.c != 3) + (given.n.a != -3);
    struct IntPackedUnion given_union = give_int_packed_union(3);
    errors += (given_union.i != 3) + (given_union.u.m0 != 1.5);

    struct ZeroInt zero_int = { 1, 2 };
    struct ZeroLong zero_long = { 3, 4 };
    struct ZeroMiddle zero_middle = { 5, 6, 7, 8 };
    struct ZeroShort zero_short = { 1, -1 };
    struct ZeroPragma zero_pragma = { 9, 10 };
    errors += take_zero_int(zero_int, 100) != 112;
    errors += take_zero_long(zero_long, 100) != 134;
    errors += take_zero_middle(zero_middle, 100) != 5678 + 100;
    errors += take_zero_short(zero_short, 100) != 109;
    errors += take_zero_pragma(zero_pragma, 100) != 200;
    struct ZeroLong given_long = give_zero_long(7);
    errors += (given_long.c != 7) + (given_long.d != 8);
    struct ZeroMiddle given_middle = give_zero_middle(7);
    errors += (given_middle.m0 != 7) + (given_middle.m1_0 != 8) + (given_middle.m1_2 != 9) + (given_middle.m2 != 10);
    return errors != 0;
}
