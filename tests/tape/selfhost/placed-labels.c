// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252's named sections holding the addresses of symbols that #4620's asm labels join to others of the unit: each
// relocation in a named section takes the symbol kept, and the object has one symbol a name, as clang's.
extern long target_value;
extern long alias_value __asm__("target_value");
long target_value = 41;
long helper(long x);
extern long helper_alias(long) __asm__("helper");
long helper(long x)
{
    return x * 2;
}
typedef long (*Fn)(long);
static long* where __attribute__((section("lab_data"))) = &alias_value;
static const Fn calls[] __attribute__((section("lab_calls"))) = { helper_alias, helper };
long run(long x)
{
    *where += x;
    return calls[0](target_value) * 1000 + calls[1](x) + *where * 1000000;
}
