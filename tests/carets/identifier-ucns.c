// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
int a\u2603b = 1;
int a\N{SNOWMAN}b = 2;
int face\U0001F600name = 3;
int face\u{1F600}name = 4;
int after_recovery(void)
{
    return a\u2603b + missing_after_recovery;
}
