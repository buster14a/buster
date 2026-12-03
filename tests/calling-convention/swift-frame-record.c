// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include <stdbool.h>
#include <stdint.h>

#define CONTEXT __attribute__((swift_async_context))
#define NOINLINE __attribute__((noinline))
#define TAG (UINT64_C(1) << 60)

NOINLINE unsigned child(void *context CONTEXT, const volatile uintptr_t *parent,
                        long a, long b, long c, long d, long e, long f, long g);

#ifdef CALLER
static NOINLINE unsigned parent(void *context CONTEXT, void *next)
{
    const volatile uintptr_t *frame = __builtin_frame_address(0);
    unsigned result = child(next, frame, 1, 2, 3, 4, 5, 6, 7);
    return result + ((frame[0] & TAG) != 0 && frame[-1] == (uintptr_t)context && frame[1] != 0);
}

static NOINLINE unsigned ordinary(void)
{
    const volatile uintptr_t *frame = __builtin_frame_address(0);
    return (frame[0] & TAG) != 0;
}

int main(void)
{
    int a, b;
    return parent(&a, &b) != 29 || ordinary() != 0;
}
#else
NOINLINE unsigned child(void *context CONTEXT, const volatile uintptr_t *parent,
                        long a, long b, long c, long d, long e, long f, long g)
{
    const volatile uintptr_t *frame = __builtin_frame_address(0);
    const uintptr_t tagged = frame[0];
    const bool frame_matches = (tagged & TAG) != 0 && (tagged & ~TAG) == (uintptr_t)parent &&
                               frame[-1] == (uintptr_t)context && frame[1] != 0;
    return frame_matches ? (unsigned)(a + b + c + d + e + f + g) : 0;
}
#endif
