// std: all
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A macro call with an argument less than its macro has parameters (#6198).
#define TWO(x, y) x
TWO(1)
