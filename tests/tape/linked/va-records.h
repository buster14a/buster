// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

struct __attribute__((aligned(16))) GPRecord
{
    long first;
    long second;
};

struct __attribute__((aligned(16))) GPPadded
{
    long first;
};

struct __attribute__((aligned(16))) SSERecord
{
    double first;
    double second;
};

struct __attribute__((aligned(16))) SSEPadded
{
    double first;
};

struct __attribute__((aligned(16))) MixedRecord
{
    double first;
    long second;
};

long take_gp_record(int count, ...);
long take_gp_padded(int count, ...);
long take_sse_record(int count, ...);
long take_sse_padded(int count, ...);
long take_mixed_record(int gp_count, int sse_count, ...);
