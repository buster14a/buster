// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wuninitialized (#4250): a scalar local read before anything writes it.
int uninitialized(int x) { int y; if (x) x = y; return x; }
