// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4303: record varargs when their register classes are available or exhausted.

#include "va-records.h"

long take_gp_record(int count, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, count);
    long errors = 0;
    for (int i = 0; i < count; i += 1)
    {
        errors += __builtin_va_arg(ap, long) != i + 1;
    }
    struct GPRecord record = __builtin_va_arg(ap, struct GPRecord);
    long tail = __builtin_va_arg(ap, long);
    __builtin_va_end(ap);
    return errors + (record.first != 17) + (record.second != 29) + (tail != 99);
}

long take_gp_padded(int count, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, count);
    long errors = 0;
    for (int i = 0; i < count; i += 1)
    {
        errors += __builtin_va_arg(ap, long) != i + 1;
    }
    struct GPPadded record = __builtin_va_arg(ap, struct GPPadded);
    long tail = __builtin_va_arg(ap, long);
    __builtin_va_end(ap);
    return errors + (record.first != 17) + (tail != 99);
}

long take_sse_record(int count, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, count);
    long errors = 0;
    for (int i = 0; i < count; i += 1)
    {
        errors += __builtin_va_arg(ap, double) != i + 1;
    }
    struct SSERecord record = __builtin_va_arg(ap, struct SSERecord);
    double tail = __builtin_va_arg(ap, double);
    __builtin_va_end(ap);
    return errors + (record.first != 17.0) + (record.second != 29.0) + (tail != 99.0);
}

long take_sse_padded(int count, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, count);
    long errors = 0;
    for (int i = 0; i < count; i += 1)
    {
        errors += __builtin_va_arg(ap, double) != i + 1;
    }
    struct SSEPadded record = __builtin_va_arg(ap, struct SSEPadded);
    double tail = __builtin_va_arg(ap, double);
    __builtin_va_end(ap);
    return errors + (record.first != 17.0) + (tail != 99.0);
}

long take_mixed_record(int gp_count, int sse_count, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, sse_count);
    long errors = 0;
    for (int i = 0; i < gp_count; i += 1)
    {
        errors += __builtin_va_arg(ap, long) != i + 1;
    }
    for (int i = 0; i < sse_count; i += 1)
    {
        errors += __builtin_va_arg(ap, double) != i + 1;
    }
    struct MixedRecord record = __builtin_va_arg(ap, struct MixedRecord);
    long gp_tail = __builtin_va_arg(ap, long);
    double sse_tail = __builtin_va_arg(ap, double);
    __builtin_va_end(ap);
    return errors + (record.first != 17.0) + (record.second != 29) + (gp_tail != 99) + (sse_tail != 101.0);
}
