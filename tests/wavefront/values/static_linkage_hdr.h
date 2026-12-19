// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Header declaring static and static-inline prototypes without definitions (#5394).
#ifndef BUSTER_TEST_STATIC_LINKAGE_HDR_H
#define BUSTER_TEST_STATIC_LINKAGE_HDR_H

static int slh_plain(int x);
static int slh_extern(int x);
static inline int slh_inl_live(int x);
static inline int slh_inl_dead(int x);
static int slh_kept(int x) __attribute__((used));

#endif
