// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// __has_include still answers 0 for a missing header instead of failing (#5316).
#if __has_include(<missing.h>) || __has_include("missing.h")
int have_header;
#else
int no_header;
#endif
