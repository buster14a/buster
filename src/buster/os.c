// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "os.h"

bool wf_libc_late;
void (*wf_libc_late_init)(void);
