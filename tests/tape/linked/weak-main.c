// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

int check_weak_address(int defined);

int main(int argc, char** argv)
{
    (void)argv;
    return check_weak_address(argc > 1) != 0;
}
