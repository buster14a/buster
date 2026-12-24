// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Runs return_bounds.c's functions on structures at the end and at the start of a page between two without access (#6257), so
// a load that leaves the structure on either side faults, and prints the bytes returned. The values suite builds this with clang.

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "return_bounds.h"

#define RB_DECLARE(T, SKIP) \
    T rb_pointer_##T(const T* p); \
    T rb_element_##T(const T* const* rows, long i); \
    T rb_member_##T(const T##Member* p); \
    T rb_either_##T(int first, const T* a, const T* b); \
    T rb_cleanup_##T(const T* p, int* left); \
    T rb_local_##T(const T* p); \
    T rb_volatile_##T(const volatile T* p); \
    T rb_constant_local_##T(const T* p); \
    T rb_volatile_local_##T(const T* p); \
    T rb_volatile_parameter_##T(volatile T value); \
    T rb_parameter_##T(T##Holder holder); \
    unsigned long rb_waiting_##T(int first, const T* a, const T* b, unsigned long x, unsigned long y);
RB_CASES(RB_DECLARE)

#define RB_DECLARE_ATOMIC(T, SKIP) \
    T rb_atomic_##T(const _Atomic T* p); \
    T rb_atomic_local_##T(T from);
RB_ATOMIC_CASES(RB_DECLARE_ATOMIC)

static void rb_show(const char* type, const char* how, const void* value, size_t skip, size_t size)
{
    printf("%s %s:", type, how);
    for (size_t i = skip; i < size; i += 1u)
    {
        printf(" %02x", ((const unsigned char*)value)[i]);
    }
    printf("\n");
}

#define RB_SHOW(T, HOW, CALL, SKIP) \
    { \
        const T value = CALL; \
        rb_show(#T, HOW, &value, SKIP, sizeof(value)); \
    }

#define RB_RUN(T, SKIP) \
    { \
        const T* const last = (const T*)(end - sizeof(T)); \
        const T* const first = (const T*)start; \
        const T* const rows[2] = { NULL, last - 2 }; \
        T##Holder holder; \
        int left = 0; \
        memcpy(&holder, end - sizeof(holder), sizeof(holder)); \
        RB_SHOW(T, "at the end", rb_pointer_##T(last), SKIP) \
        RB_SHOW(T, "at the start", rb_pointer_##T(first), SKIP) \
        RB_SHOW(T, "element", rb_element_##T(rows, 2), SKIP) \
        RB_SHOW(T, "member", rb_member_##T((const T##Member*)(end - sizeof(T##Member))), SKIP) \
        RB_SHOW(T, "the one", rb_either_##T(1, last, first), SKIP) \
        RB_SHOW(T, "the other", rb_either_##T(0, first, last), SKIP) \
        RB_SHOW(T, "cleanup", rb_cleanup_##T(last, &left), SKIP) \
        RB_SHOW(T, "local", rb_local_##T(last), SKIP) \
        RB_SHOW(T, "volatile", rb_volatile_##T(last), SKIP) \
        RB_SHOW(T, "constant local", rb_constant_local_##T(last), SKIP) \
        RB_SHOW(T, "volatile local", rb_volatile_local_##T(last), SKIP) \
        RB_SHOW(T, "volatile parameter", rb_volatile_parameter_##T(*last), SKIP) \
        RB_SHOW(T, "parameter", rb_parameter_##T(holder), SKIP) \
        printf(#T " waiting: %lx %lx, left %d\n", rb_waiting_##T(1, last, first, 40u, 2u), rb_waiting_##T(0, first, last, 7u, 90u), left); \
    }

#define RB_RUN_ATOMIC(T, SKIP) \
    { \
        const _Atomic T* const last = (const _Atomic T*)(end - sizeof(_Atomic T)); \
        RB_SHOW(T, "atomic", rb_atomic_##T(last), SKIP) \
        RB_SHOW(T, "atomic local", rb_atomic_local_##T(*(const T*)(end - sizeof(T))), SKIP) \
    }

int main(void)
{
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    unsigned char* const map = mmap(NULL, 3u * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    int result = 1;
    if (map != MAP_FAILED)
    {
        unsigned char* const start = map + page;
        unsigned char* const end = start + page;
        for (size_t i = 0u; i < page; i += 1u)
        {
            // No byte is like one near it, so a wrong place shows.
            start[i] = (unsigned char)(0x11u + i * 0x1du);
        }
        if (mprotect(map, page, PROT_NONE) == 0 && mprotect(end, page, PROT_NONE) == 0)
        {
            RB_CASES(RB_RUN)
            RB_ATOMIC_CASES(RB_RUN_ATOMIC)
            result = 0;
        }
    }
    return result;
}
