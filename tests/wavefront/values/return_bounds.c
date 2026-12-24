// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Structures of 1 to 16 bytes returned in general registers from where a pointer leads (#6257): no load may leave the
// structure. return_bounds_main.c puts each between pages without access, at the start and at the end of the one that has it,
// and prints what comes back; the values suite compares that with clang. It also reads the object: rb_pointer_, rb_volatile_
// and both of rb_local's kinds must load each byte once and no other, and rb_atomic_ the whole object at once.

#include "return_bounds.h"

static void rb_leave(int** scope)
{
    **scope += 1;
}

// In turn: through a pointer; an element; a member; one of two; past a variable with a cleanup, which buster-wf-opt leaves to
// the lowering of -O0; a local between others; a parameter in memory; and by a body with two returns that nothing defines for
// a call (C17 6.7.4p7), so that it stands in its caller's place, where seven operands wait in registers. Then the qualified
// ones: an object behind a pointer, two locals and a parameter.
#define RB_DEFINE(T, SKIP) \
    T rb_pointer_##T(const T* p) \
    { \
        return *p; \
    } \
    T rb_element_##T(const T* const* rows, long i) \
    { \
        return rows[1][i]; \
    } \
    T rb_member_##T(const T##Member* p) \
    { \
        return p->value; \
    } \
    T rb_either_##T(int first, const T* a, const T* b) \
    { \
        return first ? *a : *b; \
    } \
    T rb_cleanup_##T(const T* p, int* left) \
    { \
        int* scope __attribute__((cleanup(rb_leave))) = left; \
        *scope += 1; \
        return *p; \
    } \
    T rb_local_##T(const T* p) \
    { \
        T around[3]; \
        for (unsigned i = 0u; i < sizeof(around); i += 1u) \
        { \
            ((unsigned char*)around)[i] = (unsigned char)(0xa0u + i); \
        } \
        around[1] = *p; \
        return around[1]; \
    } \
    T rb_volatile_##T(const volatile T* p) \
    { \
        return *p; \
    } \
    T rb_constant_local_##T(const T* p) \
    { \
        const T value = *p; \
        return value; \
    } \
    T rb_volatile_local_##T(const T* p) \
    { \
        volatile T value = *p; \
        return value; \
    } \
    T rb_volatile_parameter_##T(volatile T value) \
    { \
        return value; \
    } \
    T rb_parameter_##T(T##Holder holder) \
    { \
        return holder.value; \
    } \
    static unsigned long rb_sum_##T(T value) \
    { \
        unsigned long sum = 0u; \
        for (unsigned i = SKIP; i < sizeof(value); i += 1u) \
        { \
            sum = sum * 257u + ((const unsigned char*)&value)[i]; \
        } \
        return sum; \
    } \
    inline __attribute__((always_inline)) T rb_body_##T(int first, const T* a, const T* b) \
    { \
        if (first) \
        { \
            return *a; \
        } \
        return *b; \
    } \
    unsigned long rb_waiting_##T(int first, const T* a, const T* b, unsigned long x, unsigned long y) \
    { \
        return (x ^ y) * ((x + y) ^ ((x - y) + ((x | y) * ((x & y) - ((x * y) ^ ((x * 5u) + rb_sum_##T(rb_body_##T(first, a, b)))))))); \
    }
RB_CASES(RB_DEFINE)

#define RB_DEFINE_ATOMIC(T, SKIP) \
    T rb_atomic_##T(const _Atomic T* p) \
    { \
        return *p; \
    } \
    T rb_atomic_local_##T(T from) \
    { \
        _Atomic T value = from; \
        return value; \
    }
RB_ATOMIC_CASES(RB_DEFINE_ATOMIC)
