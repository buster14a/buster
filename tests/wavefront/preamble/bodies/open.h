// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#ifndef OPEN_H
#define OPEN_H
// An enum without a body (#6202, #6225): each unit gives it one of its own, or none. refused.c needs its size. b6.c makes
// the hidden name weak, too, and in b7.c it is only hidden again.
enum open;
extern enum open* open_e;
extern enum open open_v;
enum open open_f(void);
enum open* open_g(enum open*);
extern int seen_e __attribute__((visibility("hidden")));
#endif
