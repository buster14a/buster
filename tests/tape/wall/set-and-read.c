// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A setting whose value is used reads the variable (#4250): (n = f()) > 0, a condition's k--, a comma's right operand.
int f(void);
int set_and_read(int k) { int n, m, i, j; for (i = 0, j = 0; (n = f()) > 0; i++, j++) { } while (k--) { } m = 0, m++; return i; }
