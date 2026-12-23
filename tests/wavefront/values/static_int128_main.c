// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Prints the bytes of static_int128.c's objects; the values suite builds this with clang.
#include <stdio.h>
#include <string.h>

typedef __int128 S;

struct Object
{
    const char* name;
    const void* data;
    unsigned long size;
    unsigned long step;
};

extern const struct Object wide_objects[];
extern const int wide_object_count;
const S* block_objects(int which);
const S* thread_object(void);
long pointer_index(int which);

static void print_bytes(const char* name, unsigned long index, const void* data, unsigned long size)
{
    const unsigned char* const bytes = data;
    printf("%s %lu ", name, index);
    for (unsigned long i = size; i > 0; i -= 1)
    {
        printf("%02x", bytes[i - 1]);
    }
    printf("\n");
}

int main(void)
{
    for (int i = 0; i < wide_object_count; i += 1)
    {
        const struct Object* const o = &wide_objects[i];
        const unsigned long step = o->step != 0 ? o->step : o->size;
        // A long double's last 6 bytes are padding.
        const unsigned long shown = strcmp(o->name, "to_long_double") == 0 ? 10 : step;
        for (unsigned long at = 0; at < o->size; at += step)
        {
            print_bytes(o->name, at / step, (const char*)o->data + at, shown);
        }
    }
    for (int i = 0; i < 4; i += 1)
    {
        print_bytes("block", (unsigned long)i, block_objects(i), sizeof(S));
    }
    print_bytes("thread", 0, thread_object(), sizeof(S));
    printf("pointers %ld %ld %ld\n", pointer_index(0), pointer_index(1), pointer_index(2));
    return 0;
}
