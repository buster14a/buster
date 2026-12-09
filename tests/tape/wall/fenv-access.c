// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunknown-pragmas (#4250): clang's Linux mode has no handler of fenv_access.
#pragma fenv_access(on)
int fenv_access(int x) { return x; }
