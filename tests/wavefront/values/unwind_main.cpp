// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// C++ half of the #5615 fixture: throw through each ordinary C frame, catch on the other side, and make sure
// backtrace() walks the wavefront frames under deep's tail of calls.
#include <cstdio>
#include <cstring>
#include <execinfo.h>
#include <stdexcept>

typedef struct UnwindBig UnwindBig;
struct UnwindBig
{
    long v[6];
};

extern "C"
{
int uw_middle(int (*cb)(int), int v);
int uw_deep(int (*cb)(int), int n);
long uw_five(long (*cb)(long), long a, long b, long c, long d, long e, long f);
int uw_static_entry(int (*cb)(int), int v);
int uw_alias(int (*cb)(int), int v);
int uw_variadic(int (*cb)(int), int count, ...);
UnwindBig uw_big(long (*cb)(long), long v);
long uw_aligned(long (*cb)(long), long a, long b, long c, long d, long e, long g);
}

static int failures;

static void note(bool ok)
{
    if (!ok)
    {
        failures += 1;
    }
}

__attribute__((noinline)) static int thrower(int v)
{
    if (v > 0)
    {
        throw std::runtime_error("boom");
    }
    return v;
}

__attribute__((noinline)) static int tracer(int v)
{
    (void)v;
    void* frames[64];
    return backtrace(frames, 64);
}

__attribute__((noinline)) static long identity_long(long v)
{
    return v;
}

__attribute__((noinline)) static long tracer_long(long v)
{
    (void)v;
    void* frames[64];
    return backtrace(frames, 64);
}

__attribute__((noinline)) static long thrower_long(long v)
{
    if (v >= 0)
    {
        throw std::runtime_error("five");
    }
    return v;
}

__attribute__((noinline)) static int thrower_static(int v)
{
    if (v > 0)
    {
        throw 9;
    }
    return v;
}

__attribute__((noinline)) static int thrower_alias(int v)
{
    if (v > 0)
    {
        throw 11;
    }
    return v;
}

__attribute__((noinline)) static int thrower_variadic(int v)
{
    if (v > 0)
    {
        throw 13;
    }
    return v;
}

__attribute__((noinline)) static long thrower_big(long v)
{
    if (v >= 0)
    {
        throw 7;
    }
    return v;
}

static void check_live(long a, long b, long c, long d, long e)
{
    note(a == 101 && b == 202 && c == 303 && d == 404 && e == 505);
}

int main()
{
    {
        bool caught = false;
        try
        {
            uw_middle(thrower, 1);
        }
        catch (const std::exception& e)
        {
            caught = std::strcmp(e.what(), "boom") == 0;
        }
        note(caught);
    }
    {
        bool caught = false;
        try
        {
            uw_deep(thrower, 5);
        }
        catch (...)
        {
            caught = true;
        }
        note(caught);
    }
    {
        const long a = 101;
        const long b = a * 2;
        const long c = a * 3;
        const long d = a * 4;
        const long e = a * 5;
        bool caught = false;
        try
        {
            uw_five(thrower_long, 1, 2, 3, 4, 5, 6);
        }
        catch (const std::exception& ex)
        {
            caught = std::strcmp(ex.what(), "five") == 0;
        }
        note(caught);
        check_live(a, b, c, d, e);
    }
    {
        bool caught = false;
        try
        {
            uw_static_entry(thrower_static, 9);
        }
        catch (int value)
        {
            caught = value == 9;
        }
        note(caught);
    }
    {
        bool caught = false;
        try
        {
            uw_alias(thrower_alias, 1);
        }
        catch (int value)
        {
            caught = value == 11;
        }
        note(caught);
    }
    {
        bool caught = false;
        try
        {
            uw_variadic(thrower_variadic, 3, 1L, 2L, 3L);
        }
        catch (int value)
        {
            caught = value == 13;
        }
        note(caught);
    }
    {
        bool caught = false;
        UnwindBig out = {};
        try
        {
            out = uw_big(thrower_big, 5);
        }
        catch (int value)
        {
            caught = value == 7;
        }
        note(caught && out.v[0] == 0);
    }
    {
        const int frames = uw_deep(tracer, 5) - 5 - 3;
        note(frames >= 8);
    }
    {
        // 2*3 + 4*5 + 6*7 + 8*11 + 10*13 + 7 (g) is 293; the callback adds buf[3] (7) and the address modulo 64 (0).
        note(uw_aligned(identity_long, 1, 2, 3, 4, 5, 7) == 300);
        const long a = 101;
        const long b = a * 2;
        const long c = a * 3;
        const long d = a * 4;
        const long e = a * 5;
        bool caught = false;
        try
        {
            uw_aligned(thrower_long, 1, 2, 3, 4, 5, 7);
        }
        catch (const std::exception& ex)
        {
            caught = std::strcmp(ex.what(), "five") == 0;
        }
        note(caught);
        check_live(a, b, c, d, e);
        note(uw_aligned(tracer_long, 1, 2, 3, 4, 5, 7) - 293 >= 4);
    }
    if (failures != 0)
    {
        std::printf("unwind failures %d\n", failures);
        return 1;
    }
    std::puts("unwind ok");
    return 0;
}
