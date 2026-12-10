// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A condition whose constant operand comes after a tested one, `n && 1` or `n || 0`, is none clang's CFG knows: the if's
// other side is reached, so control reaches each function's end (-Wreturn-type, #4733); the unit leaves.
int anded(int n) { if (n && 1) return 1; }
int ored(int n) { if (n || 0) return 1; }
