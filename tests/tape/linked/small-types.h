// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: records that hold a _Float16, a __bf16 or a _BitInt, passed and returned as clang classes them: a 16-bit
// floating member is SSE (two of them with a float, one vector register; beside a short, INTEGER), a _BitInt INTEGER.

struct HalfShort
{
    _Float16 a;
    short b;
};

struct BrainFloats
{
    __bf16 a;
    __bf16 b;
    float c;
};

struct HalfPair
{
    _Float16 a;
    double b;
};

struct Bits
{
    _BitInt(37) a;
    unsigned _BitInt(100) b;
};

struct HalfShort half_short(struct HalfShort s, long k);
struct BrainFloats brain_floats(struct BrainFloats s);
struct HalfPair half_pair(struct HalfPair s, struct HalfPair t);
struct Bits bits(struct Bits s, long k);
