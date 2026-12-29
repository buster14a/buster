// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Attributes immediately before the first parameter declaration of an old-style function definition belong to the
// function, matching clang (#6624): weak, aligned(256), visibility("hidden") and section("sx").

int a1(x) __attribute__((weak)) int x;
{
    return x;
}

int a2(x) __attribute__((aligned(256))) int x;
{
    return x;
}

int a3(x) __attribute__((visibility("hidden"))) int x;
{
    return x;
}

int a4(x) __attribute__((section("sx"))) int x;
{
    return x;
}
