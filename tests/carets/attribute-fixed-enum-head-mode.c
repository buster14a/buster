// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

enum __attribute__((mode(QI))) Narrow : int { NarrowValue = -100, NarrowSize = sizeof(enum Narrow) };
enum __attribute__((mode(QI))) UnsignedNarrow : unsigned int { UnsignedValue = 200 };
enum __attribute__((mode(QI), mode(HI))) Short : int { ShortValue = -1000 };
enum [[gnu::mode(QI)]] Standard : int { StandardValue = -4 };
enum __attribute__((mode(QI))) Forward : int;
enum Forward : signed char { ForwardValue = -120 };

_Static_assert(sizeof(enum Narrow) == 1 && NarrowSize == 1, "header mode applies before the enumerators");
_Static_assert(sizeof(enum UnsignedNarrow) == 1 && UnsignedValue == 200, "mode keeps unsignedness");
_Static_assert(sizeof(enum Short) == 2 && ShortValue == -1000, "last header mode applies");
_Static_assert(sizeof(enum Standard) == 1 && StandardValue == -4, "scoped attribute");
_Static_assert(sizeof(enum Forward) == 1 && ForwardValue == -120, "forward mode is the underlying type");

#ifndef VALID_ONLY
#define VECTOR_MODE __attribute__((mode(V2SI)))
enum VECTOR_MODE InvalidVector : int { VectorValue = 512 };
enum __attribute__((mode(NOSUCH), mode(QI))) UnknownMode : int { UnknownValue = 2 };
enum __attribute__((mode(TF))) Incompatible : int { IncompatibleValue = 3 };
enum __attribute__((mode(QI))) OutOfRange : int { BeyondMode = 200 };
_Static_assert(sizeof(enum InvalidVector) == 4 && VectorValue == 512, "rejected vector mode keeps the written base");
_Static_assert(sizeof(enum UnknownMode) == 1, "later valid mode still applies");
_Static_assert(sizeof(enum Incompatible) == 16, "layout follows the incompatible mode during recovery");
int independent = absent;
#endif
