// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A header guarded with digraph directives (#5303), included twice: its guard is read, not taken for a guarded header's.
%:ifndef DIGRAPH_H
%:define DIGRAPH_H
int dg_hdr_once = 1;
%:else
int dg_hdr_twice = 2;
%:endif
