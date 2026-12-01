// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define BAD_EVALUATED "\x123"
#define BAD_MESSAGE "\e"
#define STRING_PAIR "\x" "\777"
#define ASSERT_MESSAGE(text) _Static_assert(1, text)
const char *first = BAD_EVALUATED;
__attribute__((deprecated(BAD_MESSAGE))) int later;
ASSERT_MESSAGE("\q");
const char *last = STRING_PAIR;
