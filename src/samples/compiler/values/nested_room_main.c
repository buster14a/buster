// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of nested_room.c; the values suite builds this with clang.

#include <stdio.h>

int nested_room_fill(int seed);
unsigned long nested_room_size(int which);
long nested_room_step(int row);

int main(void)
{
    for (int i = 0; i < 5; i += 1)
    {
        printf("size %d %lu, row %ld\n", i, nested_room_size(i), nested_room_step(i));
    }
    printf("members %d\n", nested_room_fill(3));
    return 0;
}
