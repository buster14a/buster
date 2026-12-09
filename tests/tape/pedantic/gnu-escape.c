// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// -Wpedantic (#4648): GNU's \e escape; the -Wall variant leaves.
const char* escape(void) { return "\e[0m"; }
