// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Unguarded pop header: must not be replayed as a no-op even if a prior unit saw `outer` unmatched.
#pragma pack(pop, outer)
