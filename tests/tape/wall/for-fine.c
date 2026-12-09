// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// For statements -Wfor-loop-analysis is quiet on (#4250): a changed variable, a break, a call in the condition.
int more(int);
int for_fine(int n) { int r = 0, i = 0; for (; i < n; ) { i += 2; } for (; r < n; ) { break; } for (; more(r); ) { r++; } return r + i; }
