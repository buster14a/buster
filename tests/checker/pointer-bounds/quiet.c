// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4526: a step back by an unsigned constant (negated, it is negative), a 64-bit ~0 that wraps, a step whose next
// element stays in the address space, a bounded array's (-Warray-bounds-pointer-arithmetic's, off by default), one
// no path reaches, and one in sizeof's operand stay quiet.
struct Inner { long a[4]; int b; };
long sub(long* v) { return *(v - (1ULL << 62)); }
long* compound_sub(long* v) { v -= 1ULL << 62; return v; }
long wrapped(long* v) { return *(v + 0xffffffffffffffffUL); }
char* chars(char* v) { return v + (1ULL << 63); }
int* small(int* v) { return v + 1000; }
int* bounded(void) { static int a[2]; return a + 5; }
long* inner(struct Inner* s) { return s->a + (1ULL << 62); }
long* unreached(long* v) { if (0) return v + (1ULL << 62); return v; }
int query(long* v) { return sizeof(v + (1ULL << 62)); }
long* u32(long* v) { return v - 4294967295u; }
long* s32(long* v) { return v - (-2147483647 - 1); }
