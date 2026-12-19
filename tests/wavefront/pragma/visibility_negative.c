// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Malformed or unknown #pragma GCC visibility pragmas are ignored by clang (with an ignored-pragmas warning), leaving
// the visibility stack unchanged (#5303): missing ')', extra tokens, an unknown visibility, or a missing operand in
// both #pragma and _Pragma forms must give clang's symbols.
#pragma GCC visibility push(hidden)
int pvn_missing_directive_outer;
#pragma GCC visibility push(hidden
int pvn_missing_directive_inner;
#pragma GCC visibility pop
int pvn_missing_directive_after;

#pragma GCC visibility push(protected)
int pvn_missing_operator_outer;
_Pragma("GCC visibility push(hidden")
int pvn_missing_operator_inner;
_Pragma("GCC visibility pop")
int pvn_missing_operator_after;

#pragma GCC visibility push(hidden)
int pvn_extra_push_outer;
#pragma GCC visibility push(hidden) junk
int pvn_extra_push_inner;
#pragma GCC visibility pop
int pvn_extra_push_after;

#pragma GCC visibility push(protected)
int pvn_extra_pop_outer;
#pragma GCC visibility pop junk
int pvn_extra_pop_inner;
#pragma GCC visibility pop
int pvn_extra_pop_after;

#pragma GCC visibility push(hidden)
int pvn_unknown_outer;
#pragma GCC visibility push(foo)
int pvn_unknown_inner;
_Pragma("GCC visibility push(bar)")
int pvn_unknown_inner2;
#pragma GCC visibility pop
int pvn_unknown_after;

#pragma GCC visibility push()
int pvn_empty_directive;
_Pragma("GCC visibility push")
int pvn_empty_operator;
