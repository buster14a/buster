// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

extern const int icf_public0;
extern const int icf_public1;
extern int icf_sum(void);

int main(void)
{
    // Load both addresses at run time, even if the compiler assumes the two objects are distinct.
    const int* volatile left = &icf_public0;
    const int* volatile right = &icf_public1;
    return left == right || *left != 21 || *right != 21 || icf_sum() != 42;
}
