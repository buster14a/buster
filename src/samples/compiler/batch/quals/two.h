// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#ifndef TWO_H
#define TWO_H
// one.h's names with other qualifiers.
typedef const int**** deep_t;
typedef int* const**** deep_r;
typedef void deep_fn(deep_t, const char**** (*)(void));
struct deep_s
{
    const long***** m;
    deep_fn* f;
};
extern deep_t deep_e;
extern deep_t* const deep_p;
deep_t deep_f(deep_t, deep_r);
void deep_g(const int**** a, const short*** (*b)[2]);
extern deep_fn deep_h;
// NEXT if e has type T.
#define IF(e, T, NEXT) _Generic((e), T: NEXT, default: "quals wrong")
#define IF_DEEP(NEXT) \
    IF(deep_e, const int****, \
    IF(&deep_e, const int*****, \
    IF(deep_p, const int*****, \
    IF(deep_f, const int**** (*)(const int****, int* const****), \
    IF(deep_g, void (*)(const int****, const short*** (*)[2]), \
    IF(deep_h, void (*)(const int****, const char**** (*)(void)), \
    IF(((struct deep_s*)0)->m, const long*****, \
    IF(((struct deep_s*)0)->f, void (*)(const int****, const char**** (*)(void)), NEXT))))))))
#endif
