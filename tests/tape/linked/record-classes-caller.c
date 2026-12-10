// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4694, #4695, #4698: this caller is cross-linked with the other compiler's callee.

#include "record-classes.h"

_Static_assert(sizeof(struct Empty) == 0 && sizeof(struct Zero) == 0, "empty records");
_Static_assert(sizeof(struct EmptyInside) == 16 && sizeof(struct EmptyFirst) == 8 && sizeof(struct EmptyArray) == 8, "records with empty members");
_Static_assert(sizeof(struct PadDouble) == 16 && sizeof(struct PadOnly) == 8 && sizeof(struct PadOnlyTwo) == 16, "padding records");
_Static_assert(sizeof(struct Flexible) == 8 && sizeof(struct FlexibleChars) == 4 && sizeof(union FlexibleUnion) == 8, "flexible records");

int record_classes_seen;

int main(void)
{
    long errors = 0;
    struct Empty empty = give_empty(7, 9);
    (void)empty;
    errors += record_classes_seen != 3;
    record_classes_seen = 0;
    struct Zero zero = give_zero(7, 9);
    (void)zero;
    errors += record_classes_seen != 3;
    struct Empty e = { };
    errors += take_empty(e, 5, e, 6) != 56;
    struct EmptyInside inside = { 7, { }, 1.5f, 2.0 };
    struct EmptyFirst first = { { }, 5 };
    struct EmptyLast last = { 6, { } };
    struct EmptyArray array = { 9.0, { } };
    errors += take_inside(inside) != 7 * 100 + 15 + 2;
    errors += take_first(first) != 5;
    errors += take_last(last) != 6;
    errors += take_array(array) != 9;
    errors += give_last(8).a != 9;
    errors += give_first(8).a != 10;

    struct PadDouble pad_double;
    pad_double.d = 3.0;
    struct PadLong pad_long;
    pad_long.l = 11;
    struct PadInts pad_ints;
    pad_ints.d = 16.0;
    struct PadByte pad_byte;
    pad_byte.d = 44.0;
    struct PadSecond pad_second = { 6.0 };
    struct PadOnly pad_only;
    struct PadOnlyTwo pad_only_two;
    errors += take_pad_double(pad_double, 1000, 1.0) != 1004;
    errors += take_pad_long(pad_long, 1000) != 1011;
    errors += take_pad_ints(pad_ints, 1000) != 1016;
    errors += take_pad_byte(pad_byte, 1000) != 1044;
    errors += take_pad_second(pad_second, 1000) != 1006;
    errors += take_pad_only(pad_only, 5, pad_only_two, 7) != 57;
    errors += take_pad_late(1, 2, 3, 4, 5, 6, pad_long, 7) != 21 + 1100 + 7000;
    errors += take_pad_late_sse(1, 2, 3, 4, 5, 6, 7, 8, pad_double, 9) != 36 + 300 + 9000;
    errors += give_pad_long(4).l != 4;
    errors += give_pad_double(3).d != 3.5;
    struct PadOnly given = give_pad_only(9);
    (void)given;

    struct Flexible flexible = { 7 };
    struct FlexibleChars chars = { 90 };
    struct EndsFlexible ends = { 5, { 6 } };
    union FlexibleUnion flexible_union;
    flexible_union.a = 3;
    errors += take_flexible(flexible) != 7;
    errors += take_flexible_chars(chars, 4) != 94;
    errors += take_ends_flexible(ends, 100) != 165;
    errors += take_flexible_union(flexible_union, 100) != 103;
    errors += give_flexible_chars(5).m0 != 5;
    return errors != 0;
}
