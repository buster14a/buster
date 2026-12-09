// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Parameters with the unused attribute, before or after their names, that their functions only set (#4675): neither
// -Wunused-parameter nor -Wunused-but-set-parameter says them, as clang doesn't, so the -Wall variant that reports
// writes the unit.
int before(int __attribute__((unused)) quiet, int read)
{
    quiet = 1;
    return read;
}

int after(int quiet __attribute__((unused)), int read)
{
    quiet += read;
    return read;
}
