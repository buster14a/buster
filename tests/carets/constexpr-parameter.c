// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
#ifdef CONSTEXPR_VALID
int f(int constexpr);
#else
int f(int constexpr);
int g(int constexpr x);
#endif
