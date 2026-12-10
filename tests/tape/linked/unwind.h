// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4734: functions unwound from every instruction, their returns' among them.

long unwind_begin(long x);
long unwind_leaf(long x);
long unwind_homes(long n);
long unwind_tail(long x);
long unwind_switch(long x);
long unwind_mid(long x);
long unwind_end(long x);

#define UNWIND_FUNCTIONS 7
