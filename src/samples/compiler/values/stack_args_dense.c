// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Calls that pass an argument on the stack, so close that each 16 micro-ops have one that addresses rsp, which the encoder's
// short way for the others can't take. Their relocations and branches fill the tables all the same. stack_args_dense_main.c
// has the functions that are called, and prints the sums that they make.

void sad_texts(const char* a, const char* b, const char* c, const char* d, const char* e, const char* f, int g);
void sad_sum(int a, int b, int c, int d, int e, int f, int g);
#define FOUR(x) x x x x
#define TEXTS sad_texts("a", "bc", "def", "ghij", "klmno", "pqrstu", at++);
#define MAYBE                              \
    if (at)                                \
        sad_sum(1, 2, 3, 4, 5, 6, at++);

int sad_few(int at)
{
    FOUR(FOUR(TEXTS))
    return at;
}

int sad_many(int at)
{
    FOUR(FOUR(FOUR(FOUR(FOUR(MAYBE)))))
    return at;
}
