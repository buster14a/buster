// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wunused-function, -Wunused-variable, -Wunused-const-variable (#4800): a system header's unused statics, which
// clang never says; through -isystem the -Wall variant stays on the path for them (test-tape's reporting cases),
// and here, pragma-marked, it leaves wider, still silent.
#include "unused-static-system.h"
int unused_static_system(int x) { return x; }
