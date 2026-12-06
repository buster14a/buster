// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
//
// #4191 (#3817's step 3): a function declared returns_twice marks its callers' streams
// (Tier0Function.calls_returns_twice), and the tape generator ignores the attribute. Until the hand-over carries it with
// its symbol, the sink takes no function after the declaration that calls anything: `before` and `leaf` are taken,
// `caller` and `other` (whose callee is an ordinary function) refused.
extern int ext(int a, long b);
int before(int a) { return ext(a, 1); }
extern int again(void) __attribute__((returns_twice));
int leaf(int a) { return a + 1; }
int caller(void) { return again(); }
int other(int a) { return ext(a, 2); }
