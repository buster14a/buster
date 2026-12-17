// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// With -Inext_a alone, next_a/nx.h's #include_next finds nothing and the compile fails (#5316); with
// -Inext_a -Inext_b it reaches next_b/nx.h.
#include <nx.h>
int marker;
