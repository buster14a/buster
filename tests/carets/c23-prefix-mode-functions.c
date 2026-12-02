// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

[[gnu::mode(BOGUS), gnu::unknown]] int function(void);
[[gnu::mode(BOGUS)]] int (*returns_pointer(void))(void);
[[gnu::mode(BOGUS)]] int (*pointer_variable)(void);

[[gnu::mode(QI)]] int redeclared(void);
int redeclared(void) { return 256; }
[[gnu::mode(V2SI), gnu::unknown]] int definition(void) { return missing_body; }

[[gnu::mode(BOGUS)]] int first(void), object_after;
[[gnu::mode(BOGUS)]] int object_before, last(void);
[[gnu::mode(HI)]] int accepted_after_function(void), accepted_object;
_Static_assert(sizeof accepted_object == 2, "mode applies to a later object");

#define MODE [[gnu::mode(BOGUS)]]
MODE int macro_function(void);

[[gnu::mode(BOGUS), gnu::unknown]] int object;
[[gnu::mode(QI)]] int array[2];
[[gnu::mode(HI)]] typedef unsigned long Narrow;
_Static_assert(sizeof(Narrow) == 2, "mode applies to the typedef");
