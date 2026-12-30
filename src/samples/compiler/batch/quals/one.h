// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#ifndef ONE_H
#define ONE_H
// Qualifiers behind more than three pointers, whose codes are numbers in tables that outlive a unit (#6008). two.h gives
// the same names other ones.
typedef volatile int**** deep_t;
typedef int* restrict**** deep_r;
typedef void deep_fn(deep_t, volatile char**** (*)(void));
struct deep_s
{
    volatile long***** m;
    deep_fn* f;
};
extern deep_t deep_e;
extern deep_t* const deep_p;
deep_t deep_f(deep_t, deep_r);
void deep_g(volatile int**** a, volatile short*** (*b)[2]);
extern deep_fn deep_h;
// NEXT if e has type T.
#define IF(e, T, NEXT) _Generic((e), T: NEXT, default: "quals wrong")
#define IF_DEEP(NEXT) \
    IF(deep_e, volatile int****, \
    IF(&deep_e, volatile int*****, \
    IF(deep_p, volatile int*****, \
    IF(deep_f, volatile int**** (*)(volatile int****, int* restrict****), \
    IF(deep_g, void (*)(volatile int****, volatile short*** (*)[2]), \
    IF(deep_h, void (*)(volatile int****, volatile char**** (*)(void)), \
    IF(((struct deep_s*)0)->m, volatile long*****, \
    IF(((struct deep_s*)0)->f, void (*)(volatile int****, volatile char**** (*)(void)), NEXT))))))))
#endif
