// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wself-assign (#4250): a record assigned to itself.
struct pair { int a, b; };
int self_assign(struct pair p) { p = p; return p.a; }
