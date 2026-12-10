// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// #4252: functions of clang's preserve_most convention defined in one unit and called from the other, each compiler's
// in turn. A caller clang optimizes keeps values in the registers the convention keeps (rcx, rdx, rsi, rdi, r8 to r10,
// and rax around a call without a result in it), and the callee's frames are walked by the unwinder through their FDEs.

typedef long long PreservePair __attribute__((vector_size(16)));

__attribute__((preserve_most)) void preserve_void(long* out);
__attribute__((preserve_most)) long preserve_long(long a, long b);
__attribute__((preserve_most)) double preserve_double(double x, long n);
__attribute__((preserve_most)) PreservePair preserve_pair(PreservePair x, long n);
__attribute__((preserve_most)) const char* preserve_pointer(const char* p, unsigned n);

// The caller's: the unwinder's walk from where the callee calls it, _Unwind_Backtrace's result (5, the stack's end,
// where every frame's FDE took it to its caller's).
long preserve_walk(long seed);
