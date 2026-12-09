// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wuninitialized (#4250): a local read inside its own initializer.
int uninitialized_self(int x) { int y = y + x; return y; }
