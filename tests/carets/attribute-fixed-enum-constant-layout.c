// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

enum E : int {
    A = 200, PriorSize = sizeof(enum E)
} __attribute__((mode(QI), aligned(16)));

typedef typeof(A) Constant;
enum E object;
Constant constant_object = A;
_Static_assert(PriorSize == 4 && sizeof(enum E) == 4 && sizeof(object) == 4, "tag type retains cached layout");
_Static_assert(A == -56 && sizeof(A) == 1 && sizeof(((A))) == 1, "constant uses effective mode");
_Static_assert(sizeof(typeof(A)) == 1 && sizeof(Constant) == 1, "typeof retains the constant's layout");
_Static_assert(sizeof((enum E)A) == 4 && sizeof(+A) == 4, "an explicit cast and promotion use their own type");
_Static_assert(__builtin_types_compatible_p(typeof(A), enum E), "tag identity survives the layout difference");
_Static_assert(__builtin_types_compatible_p(typeof(A) *, enum E *), "derived types compare tag identities");
_Static_assert(_Alignof(enum E) == 4, "a prior query retains natural tag alignment");
#if __STDC_VERSION__ >= 202311L
_Static_assert(_Alignof(Constant) == 16, "C23 enumerator type retains the enum's effective alignment");
#else
_Static_assert(_Alignof(Constant) == 1, "GNU17 enumerator keeps the integer type");
#endif

static int local(void)
{
    enum L : int { LocalValue = 200, LocalSize = sizeof(enum L) } __attribute__((mode(QI)));
    _Static_assert(sizeof(enum L) == 4 && sizeof(LocalValue) == 1, "local layout views");
    return (int)sizeof(enum L) + (int)sizeof(LocalValue) + LocalSize;
}

int test(void)
{
    enum E copy = constant_object;
    switch (copy) {
    case A: return local();
    case PriorSize: return copy;
    }
    return object == constant_object;
}
#ifndef VALID_ONLY
int independent = absent;
#endif
