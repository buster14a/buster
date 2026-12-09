// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Parameters -Wextra is quiet on (#4250): read, discarded by a cast to void, and written through by a macro's
// `*(p) =`, which reads p: written.
#define STORE(p, v) (*(p) = (v), 1)
int used_parameters(int read, int ignored, long* out)
{
    (void)ignored;
    return STORE(out, read);
}
