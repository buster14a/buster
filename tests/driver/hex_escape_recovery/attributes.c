// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

void first(void) __attribute__((deprecated("before\xgafter")));
void second(void) __attribute__((deprecated("prefix" "\x" "suffix")));
void third(void) __attribute__((deprecated("\x\xg")));
void use(void)
{
    first();
    second();
    third();
}

int placed __attribute__((section("section\xg")));
int aligned_value __attribute__((deprecated("value\x"), aligned(3)));
int later = missing_after_attributes;
