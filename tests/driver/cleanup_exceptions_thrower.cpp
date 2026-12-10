// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4701: throws through the C frame of cleanup_exceptions_frame.c, whose cleanup runs at its landing pad
// before the catch prints.

#include <cstdio>

extern "C" int run();

extern "C" void boom()
{
    throw 42;
}

int main()
{
    try
    {
        run();
    }
    catch (int value)
    {
        std::printf("caught %d\n", value);
    }
    std::printf("done\n");
    return 0;
}
