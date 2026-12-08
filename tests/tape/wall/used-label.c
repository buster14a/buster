// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A label a goto names (#4250): written.
int used_label(int x) { if (x) goto done; x = 1; done: return x; }
