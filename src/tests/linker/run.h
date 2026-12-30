// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// The linker that the tests start: the buster-ld of their own build, which stands beside their program.
#pragma once

#include <buster/base.h>

char* foreign_linker(void);
