// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// dollar_names.c includes this twice: the second time its guard, whose name has a `$`, has to skip it.
#ifndef DOLLAR$NAMES_H
#define DOLLAR$NAMES_H
int dn_header = 1;
#endif
