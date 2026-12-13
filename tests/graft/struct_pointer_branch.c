// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// `if (p)` on a pointer to a struct. The engine keeps a struct's number in the type's bits; the branch it emits
// here once depended on that number (it differed for the 1,024th struct of a unit and after). The renumbering gate
// compiles this with the numbering started higher and compares the objects; main returns 0 when the branch is right.
struct Node
{
    struct Node* next;
    long value;
};

static long sum(struct Node* p)
{
    long total = 0;
    while (p)
    {
        total += p->value;
        p = p->next;
    }
    if (!p) total += 1000;
    return total;
}

int main(void)
{
    struct Node c = { 0, 3 };
    struct Node b = { &c, 2 };
    struct Node a = { &b, 1 };
    return sum(&a) == 1006 ? 0 : 1;
}
