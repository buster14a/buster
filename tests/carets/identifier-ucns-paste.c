// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#define CAT(a, b) a ## b
// Stringification keeps the rejected paste's token sequence in valid C while its lexical error remains visible.
#define STRINGIFY_RAW(x) #x
#define STRINGIFY(x) STRINGIFY_RAW(x)
const char value[] = STRINGIFY(CAT(paste, \u2603tail));
