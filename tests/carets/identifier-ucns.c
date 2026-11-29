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
int terminal\u2603 = 5;
int following\u2603\u00E9 = 6;
int precedingé\u2603tail = 7;
int named\N{LATIN SMALL LETTER E WITH ACUTE}\u2603tail = 8;
int numeric\u00E9\u2603tail = 9;
int dollar$\u2603$tail = 10;
int adjacent\u2603\u2603tail = 11;
