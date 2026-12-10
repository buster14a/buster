// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// buster#4252: x86 builtins' immediates written with sizeof, _Alignof and constants of other types than int, each an
// integer constant expression clang takes (c_intern.c's `_mm_insert_epi32(first, (int)id, BUSTER_INTERN_PREFIX_BYTES /
// sizeof(IdentId))`); sizeof's operand isn't evaluated. run's values are clang -O0's.
typedef int v4 __attribute__((vector_size(16)));
typedef unsigned IdentId;

static __attribute__((noinline)) long lanes(long x, const int* p)
{
    v4 v = { (int)x, (int)x * 3, (int)x * 5, (int)x * 7 };
    v = __builtin_ia32_vec_set_v4si(v, (int)x + 100, (int)(8 / sizeof(IdentId)));
    v = __builtin_ia32_vec_set_v4si(v, (int)x + 200, (int)(12u / 4u));
    long r = __builtin_ia32_vec_ext_v4si(v, sizeof(*p) - 4);
    r = r * 1000 + __builtin_ia32_vec_ext_v4si(v, (int)(_Alignof(long) - 7L));
    r = r * 1000 + __builtin_ia32_vec_ext_v4si(v, 2UL);
    r = r * 1000 + __builtin_ia32_vec_ext_v4si(v, (int)(sizeof(v4) / sizeof(int)) - 1);
    r = r * 1000 + __builtin_ia32_vec_ext_v4si(v, sizeof(IdentId) * 2 / 4ull - 1);
    return r;
}

long run(long x)
{
    return lanes(x, 0);
}
