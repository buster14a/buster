// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

// The RAD Debugger's lnk.c lock-free list (#4377): a 16-byte compare-exchange of a union in an aligned(16) list, its
// object and its expected and desired values all cast to `__int128 *`. clang warns nothing (the list is aligned, and
// the casts of the other two pointers aren't judged), and the path keeps the unit.
typedef union
{
    struct
    {
        void *node;
        unsigned long long tag;
    };
    unsigned long long v[2];
} Head;

typedef struct __attribute__((aligned(16)))
{
    Head head;
} List;

#define cas16(x, k, c) __atomic_compare_exchange_n((__int128 *)(x), (__int128 *)(c), *(__int128 *)(k), 0, 5, 5)

int push(List *list, void *node)
{
    Head old_head = list->head;
    Head new_head = {.node = node, .tag = old_head.tag + 1};
    return cas16(&list->head, &new_head, &old_head);
}
