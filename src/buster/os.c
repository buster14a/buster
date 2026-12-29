// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#include "os.h"

bool wf_libc_late __attribute__((used)) = false; // with its value here, so that buster-cc has it in front of its large arrays
void (*wf_libc_late_init)(void);
