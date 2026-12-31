// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The operand converts to 35, but its low byte as a float is zero (#7184).
int printf(const char*, ...);

#define BUSTER_CHECK(type, op)                                  \
    do                                                          \
    {                                                           \
        type object = 9;                                        \
        int result = op(&object, operand, __ATOMIC_RELAXED);    \
        printf(#type " " #op " %d %d\n", result, object);       \
    } while (0)

#define BUSTER_BITWISE(type)                        \
    BUSTER_CHECK(type, __atomic_and_fetch);         \
    BUSTER_CHECK(type, __atomic_or_fetch);          \
    BUSTER_CHECK(type, __atomic_xor_fetch);         \
    BUSTER_CHECK(type, __atomic_nand_fetch)

int main(void)
{
    float operand = 35.75f;
    BUSTER_BITWISE(char);
    BUSTER_BITWISE(signed char);
    BUSTER_BITWISE(unsigned char);
    return 0;
}
