// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the values of block_extern.c (#6154); the values suite builds this with clang.

#include <stdio.h>

int block_extern_values(long* out);

long be_long = 0x123456789abcd;
double be_double = 3;
char* be_string = "hey";
int be_array[3] = { 5, 6, 7 };
unsigned char be_byte = 200;
_Thread_local long be_thread = 1L << 40;
int (*be_row)[3] = &be_array;
const short be_short = -3;
const short* be_pointer = &be_short;
int be_open[4] = { 1, 2, 3, 4 };

int main(void)
{
    long values[512];
    const int n = block_extern_values(values);
    for (int i = 0; i < n; i += 1)
    {
        printf("block_extern %d %ld\n", i, values[i]);
    }
    return 0;
}
