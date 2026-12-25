// std: all
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A macro call with an argument too many, of a macro that doesn't use its parameter (#6198).
#define UNUSED(x) 1
UNUSED(1, 2)
