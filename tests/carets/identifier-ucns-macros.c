// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#define prefix 7
#define PASS(x) x
#define EMPTY(x)
int prefix\u2603tail = 1;
int after_argument(void)
{
    return PASS(prefix\N{SNOWMAN}tail) + missing_after_argument;
}
EMPTY(ignored\u2603argument)
#define BODY prefix\u2603tail
#if 0
int skipped\u2603name;
#endif
int plain; /* comment\u2603name */
int permitted\u0300name;
