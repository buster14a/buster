// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A typedef's vector_size is its own: not the next typedef's in the same function, not the next declarator's, and not the
// one of the file's declaration behind the function, during which the function can be lowered. local_vector_size_main.c
// prints the sizes and the sums.

int lvs_two(int a)
{
    typedef int V __attribute__((vector_size(16)));
    typedef int T;
    T b[3] = { a, 2, 3 };
    return (int)(sizeof(V) * 1000 + sizeof(b)) + b[0] + b[2];
}

int lvs_declarators(int a)
{
    typedef int V __attribute__((vector_size(16))), T, W __attribute__((vector_size(32)));
    T b = a;
    return (int)(sizeof(V) * 1000 + sizeof(T) * 100000 + sizeof(W)) + b;
}

int lvs_specifiers(void)
{
    typedef __attribute__((vector_size(16))) int V, W;
    {
        typedef short T;
        return (int)(sizeof(V) * 1000 + sizeof(W) * 100000 + sizeof(T));
    }
}

int lvs_behind(int a)
{
    typedef short T;
    T b[2] = { 3, 4 };
    return (int)sizeof(b) + a + b[1];
}

// The last function of the file, and one declaration behind it.
__attribute__((vector_size(16))) int lvs_never_called(int);
