// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The thread-local objects that thread_local.c reaches (#5994), one of each type in every place. OBJECTS(P, DECL) has DECL(type,
// P_name, value) for each. With WEAK, every object is an ordinary one instead, and those from outside are weak where
// thread_local.c declares them (#6106): the same operands then take their address from the global offset table.
#pragma once

#ifdef WEAK
#define _Thread_local
#define OUTSIDE extern __attribute__((weak))
#else
#define OUTSIDE extern _Thread_local
#endif

struct Large
{
    long a;
    int b[6];
    double d;
    char c[20];
};

typedef __attribute__((aligned(1))) long Unaligned;

#define SCALARS(P, X)                 \
    X(signed char, P##_i8, -7)        \
    X(unsigned char, P##_u8, 200)     \
    X(short, P##_i16, -300)           \
    X(unsigned short, P##_u16, 60000) \
    X(int, P##_i32, -70000)           \
    X(unsigned, P##_u32, 4000000000u) \
    X(long, P##_i64, -5000000000)     \
    X(unsigned long, P##_u64, 9000000000000000000u) \
    X(float, P##_f32, 1.5f)           \
    X(double, P##_f64, -2.25)
