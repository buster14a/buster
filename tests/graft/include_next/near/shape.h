// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// The wrapper: found first, hands over to the next shape.h on the include path, as a compiler's stdint.h does.
#ifndef GRAFT_NEAR_SHAPE_H
#define GRAFT_NEAR_SHAPE_H
#include_next <shape.h>
#endif
