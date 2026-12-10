// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4703: a weak attribute on an object's extern declaration after its tentative definition is dropped, as clang drops
// it: the object stays GLOBAL (another unit's definition is a duplicate). Its visibility applies. A weak attribute on a
// second tentative definition, or before the definition, makes the object WEAK.

int after;
__attribute__((weak)) extern int after;

extern int declared_first;
int declared_first;
extern int declared_first __attribute__((weak));

int hidden_after;
__attribute__((weak, visibility("hidden"))) extern int hidden_after;

int second;
__attribute__((weak)) int second;

__attribute__((weak)) extern int before;
int before;

int sum(void)
{
    return after + declared_first + hidden_after + second + before;
}
