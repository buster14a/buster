// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: enumerators past INT64_MAX, as linux/perf_event.h's perf_callchain_context has them (`(__u64)-32`):
// where no enumerator is negative clang's enum is unsigned long, every enumerator of that type, and one counted on
// from such a value stays unsigned. A switch on the enum names each, and a packed one is unsigned long too. run's
// values are clang -O0's.
typedef unsigned long long u64;
enum context
{
    CONTEXT_HV = (u64)-32,
    CONTEXT_KERNEL = (u64)-128,
    CONTEXT_USER = (u64)-512,
    CONTEXT_GUEST = (u64)-2048,
    CONTEXT_NEXT,
    CONTEXT_SMALL = 7,
    CONTEXT_MAX = (u64)-4095,
};
enum __attribute__((packed)) packed_context
{
    PACKED_LOW = 1,
    PACKED_HIGH = 0x8000000000000000ull,
};
static long name(enum context c)
{
    long result = 0;
    switch (c)
    {
        case CONTEXT_HV:
            result = 1;
            break;
        case CONTEXT_KERNEL:
            result = 2;
            break;
        case CONTEXT_USER:
            result = 3;
            break;
        case CONTEXT_GUEST:
            result = 4;
            break;
        case CONTEXT_NEXT:
            result = 5;
            break;
        case CONTEXT_SMALL:
            result = 6;
            break;
        case CONTEXT_MAX:
            result = 7;
            break;
    }
    return result;
}
long run(long x)
{
    const u64 raw = (u64)(-(x * 32));
    enum context c = (enum context)raw;
    const long shape = (long)sizeof(enum context) * 1000 + (long)sizeof(CONTEXT_HV) * 100 + (long)sizeof(enum packed_context) * 10 + (CONTEXT_HV > 0);
    const long order = (CONTEXT_NEXT == (u64)-2047) * 8 + (CONTEXT_MAX < CONTEXT_USER) * 4 + (PACKED_HIGH > PACKED_LOW) * 2 + (CONTEXT_SMALL < CONTEXT_HV);
    const long shifted = (long)(CONTEXT_USER >> 60) + (long)(c / 4096u % 1000u);
    return shape * 100000 + order * 10000 + name(c) * 1000 + name(CONTEXT_NEXT) * 100 + shifted;
}
