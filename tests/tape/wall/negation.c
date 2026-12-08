// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wtautological-negation-compare (#4250): a value or its negation.
int negation(int x) { return x || !x; }
