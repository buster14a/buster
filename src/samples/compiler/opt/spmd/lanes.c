// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// SPMD C S2 (#6126, docs/spmd.md): raw _Foreach over 8/16/32/64-bit unsigned lanes. buster-opt compiles this
// directly; clang compiles the serial oracle with -DBUSTER_ORACLE=1, defining _Foreach to for and giving every
// function a distinct name. The 100 shift count is past every element width and happens only for absent lanes,
// whose masked input load gives 0; active inputs are nonzero, so their count is below the element width.
#include <stdint.h>

typedef struct LanesResult LanesResult;
struct LanesResult
{
    uint64_t sum;
    uint64_t product;
    uint64_t and_bits;
    uint64_t or_bits;
    uint64_t xor_bits;
    uint64_t last;
};

#ifdef BUSTER_ORACLE
#define _Foreach for
#define lanes_u8 lanes_u8_oracle
#define lanes_u16 lanes_u16_oracle
#define lanes_u32 lanes_u32_oracle
#define lanes_u64 lanes_u64_oracle
#endif

#define BUSTER_LANES_TEST(fn, T) \
LanesResult fn(T* out, const T* in, int n) \
{ \
    T sum = (T)0x5bu; \
    T product = (T)0x07u; \
    T and_bits = (T)~(uint64_t)0; \
    T or_bits = (T)0x21u; \
    T xor_bits = (T)0x42u; \
    T last = (T)0xc3u; \
    _Foreach (int i = 0; i < n; ++i) \
    { \
        const T v = in[i]; \
        const T m = (T)(v ^ (T)(unsigned)i); \
        const unsigned bits = (unsigned)(sizeof(T) * 8u); \
        const unsigned count = ((unsigned)v & (bits - 1u)) | ((unsigned)(v == (T)0) * 100u); \
        const T shifted = (T)(v << count); \
        if ((v & (T)0x06u) == (T)0x02u) \
        { \
            continue; \
        } \
        T value; \
        if ((v & (T)0x04u) != (T)0) \
        { \
            if ((v & (T)0x01u) != (T)0) \
            { \
                value = (T)(shifted + (T)0x11u); \
                sum += v; \
            } \
            else \
            { \
                value = (T)(shifted ^ (T)0x5au); \
                sum -= m; \
            } \
        } \
        else if ((v & (T)0x10u) != (T)0) \
        { \
            value = (T)(shifted + m); \
        } \
        else \
        { \
            value = (T)(shifted | (T)0x03u); \
        } \
        const int keep = !((v & (T)1u) && ((m & (T)4u) || (v & (T)8u))); \
        value = (T)(value ^ (T)keep); \
        out[i] = value; \
        if ((v & (T)0x20u) != (T)0) \
        { \
            out[i] = (T)(value + (T)0x07u); \
        } \
        product *= (uint64_t)(v | (T)1u); \
        and_bits &= v; \
        or_bits |= m; \
        xor_bits ^= (T)(shifted ^ (T)0x3cu); \
        sum++; \
        if ((v & (T)0x02u) != (T)0) \
        { \
            sum--; \
        } \
        if ((v & (T)0x08u) != (T)0) \
        { \
            last = (T)(v ^ (T)0x55u); \
        } \
        if ((v & (T)0x18u) == (T)0x08u) \
        { \
            last = (T)(m + (T)0x31u); \
        } \
    } \
    LanesResult result; \
    result.sum = (uint64_t)sum; \
    result.product = (uint64_t)product; \
    result.and_bits = (uint64_t)and_bits; \
    result.or_bits = (uint64_t)or_bits; \
    result.xor_bits = (uint64_t)xor_bits; \
    result.last = (uint64_t)last; \
    return result; \
}

BUSTER_LANES_TEST(lanes_u8, uint8_t)
BUSTER_LANES_TEST(lanes_u16, uint16_t)
BUSTER_LANES_TEST(lanes_u32, uint32_t)
BUSTER_LANES_TEST(lanes_u64, uint64_t)
