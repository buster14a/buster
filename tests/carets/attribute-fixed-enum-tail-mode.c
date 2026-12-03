// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

enum Limited : int { Shifted = 200, Next } __attribute__((mode(QI)));
enum Sized : int { SizeOfSelf = sizeof(enum Sized), Original = 200 } __attribute__((mode(QI)));
enum Pointer : int { PointerSize = sizeof(enum Pointer *) } __attribute__((mode(QI)));
enum NestedQuery : int { SizeOfQuery = sizeof(sizeof(enum NestedQuery)) } __attribute__((mode(QI)));
enum ArrayQuery : int { ArraySize = sizeof(enum ArrayQuery [2][3]) } __attribute__((mode(QI)));
enum Multi : int { Initial = 512 } __attribute__((mode(QI), mode(HI)));
enum Unsigned : unsigned int { UnsignedValue = 200 } __attribute__((mode(QI)));
enum Ahead : int;
enum __attribute__((mode(QI))) Ahead : int { AheadValue = -100 };
enum Later : int;
enum Later : int { LaterValue = 200 } __attribute__((mode(QI)));
enum Remoded : int;
enum __attribute__((mode(QI))) Remoded : int;
_Static_assert(sizeof(enum Remoded) == 1, "mode on a second forward declaration");
enum Remoded : signed char { RemodedValue = 17 };
enum Forward : int;
enum { Before = sizeof(enum Forward) };
enum Forward : int { Value = 200 } __attribute__((mode(QI)));
_Static_assert(sizeof(enum Limited) == 1 && Shifted == -56 && Next == -55, "late integer conversion");
_Static_assert(sizeof(enum Sized) == 4 && SizeOfSelf == 4 && Original == -56, "preserve a layout queried in the enumeration");
_Static_assert(sizeof(enum Pointer) == 1 && PointerSize == sizeof(void *), "pointer has its own layout");
_Static_assert(sizeof(enum NestedQuery) == 1 && SizeOfQuery == sizeof(unsigned long), "inner query is unevaluated");
_Static_assert(sizeof(enum ArrayQuery) == 4 && ArraySize == 24, "array query observes its element layout");
_Static_assert(sizeof(enum Multi) == 2 && Initial == 512, "last tail mode wins");
_Static_assert(sizeof(enum Unsigned) == 1 && UnsignedValue == 200, "mode keeps unsignedness");
_Static_assert(sizeof(enum Ahead) == 1 && AheadValue == -100, "header mode on definition after a forward");
_Static_assert(sizeof(enum Later) == 1 && LaterValue == -56, "tail mode on definition after a forward");
_Static_assert(sizeof(enum Forward) == 1 && Before == 4 && Value == -56, "cached forward layout stays local to the earlier query");
int sizes(void) { return sizeof(enum Limited) + sizeof(enum Sized) + sizeof(enum Ahead) + sizeof(enum Later); }
#ifndef VALID_ONLY
#define VECTOR_MODE __attribute__((mode(V2SI)))
enum Vector : int { VectorValue = 512 } VECTOR_MODE;
enum Unknown : int { UnknownValue = 2 } __attribute__((mode(NOSUCH), mode(QI)));
enum Incompatible : int { IncompatibleValue = 3 } __attribute__((mode(TF)));
_Static_assert(sizeof(enum Vector) == 4 && VectorValue == 512, "rejected vector mode keeps the written base");
_Static_assert(sizeof(enum Unknown) == 1, "later valid mode still applies");
_Static_assert(sizeof(enum Incompatible) == 16, "layout follows the incompatible mode during recovery");
enum Ignored : int { Kept = 2 };
enum __attribute__((mode(QI))) Ignored : int;
_Static_assert(sizeof(enum Ignored) == 4 && Kept == 2, "an attribute after the definition is ignored");
int independent = absent;
#endif
