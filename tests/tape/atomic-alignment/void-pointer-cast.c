// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// A void pointer retyped to a wider type: clang knows no object behind it, so it warns nothing and emits the inline
// access, and so does the path. The cast rule (tape_cc_widens_pointee, #4377) counts only a retyping to a wider or
// more aligned pointee of a known pointee, as `(long *)&i` is; `tests/tape/atomic-typing/fetch-add-cast-wider.c` is
// that refusal.
long load(void *q)
{
    return __atomic_load_n((long *)q, 0);
}
