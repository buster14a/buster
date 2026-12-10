// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4251: __DATE__ and __TIME__ under SOURCE_DATE_EPOCH, which clang spells in UTC (tape_test_source_date_epoch sets it).
long run(long x)
{
    static const char date[] = __DATE__;
    static const char time[] = __TIME__;
    long h = x;
    for (unsigned i = 0; i < sizeof(date) - 1; i += 1)
    {
        h = h * 31 + date[i];
    }
    for (unsigned i = 0; i < sizeof(time) - 1; i += 1)
    {
        h = h * 31 + time[i];
    }
    return h;
}
