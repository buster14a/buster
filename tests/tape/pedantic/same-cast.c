// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wpedantic (#4648): a record cast to its own type ("C99 forbids casting nonscalar type to the same type").
struct same { int a; };
struct same same_cast(struct same s) { return (struct same)s; }
