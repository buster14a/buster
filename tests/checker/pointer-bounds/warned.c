// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4526: clang's CheckArrayAccess of pointer arithmetic, a constant step whose next element passes the 64-bit address
// space: "the pointer incremented by", for +, either order, +=, a step back by a negative constant, through casts and
// parentheses, and of a pointer, an incomplete, a zero-length array and a flexible array member's emulation.
struct Tail { long a[4]; };
union One { long a[1]; int b; };
long add(long* v) { return *(v + (1ULL << 62)); }
long* compound(long* v) { v += 1ULL << 62; return v; }
long* reversed(long* v) { return (1ULL << 62) + v; }
long* back(long* v) { return v - (-(1LL << 62)); }
long* compound_back(long* v) { v -= -(1LL << 62); return v; }
int* ints(int* v) { return v + (1LL << 62); }
long* cast(void* v) { return (long*)v + (1ULL << 62); }
long* tail(struct Tail* s) { return s->a + (1ULL << 62); }
long* one(union One* u) { return u->a + (1ULL << 62); }
long* parenthesized(long* v) { return (v) + ((1ULL << 62)); }
long* incomplete(void) { extern long e[]; return e + (1ULL << 62); }
long* zero(void) { static long z[0]; return z + (1ULL << 62); }
long* edge(long* v) { return v + 2305843009213693951ULL; }
_Bool compared(long* v) { return v + (1ULL << 62) != 0; }
long* wide(long* v) { return v + ((__int128)1 << 62); }
