// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wpedantic (#4648): a zero-length array, which -Wzero-length-array speaks of; the -Wall variant leaves.
struct zero_length { int count; int items[0]; };
int zero_length(struct zero_length* z) { return z->count; }
