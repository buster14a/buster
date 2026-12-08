// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunused-local-typedef (#4250): a block's typedef its scope never names.
int unused_local_typedef(int x) { typedef long wide; return x; }
