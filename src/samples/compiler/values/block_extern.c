// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Objects that a block declares first and the file declares again after it (#6154): from there on each name has the type that the
// file gives it. The engine had no type for them: it read an int, or gave the address as the value. block_extern_main.c defines
// them and prints each value, and the values suite compares them with clang's.

#define PUT(e) (out[n] = (long)(e), n += 1)

void block_extern_first(void)
{
    extern long be_long;
    extern double be_double;
    extern char *be_string;
    extern int be_array[3];
    extern unsigned char be_byte;
    extern _Thread_local long be_thread;
    extern int (*be_row)[3];
    extern const short be_short;
    extern int be_open[];
    extern struct be_struct be_record;
    be_long += 1;
    be_open[2] += be_array[1];
}
extern long be_long;
extern double be_double;
extern char *be_string;
extern int be_array[3];
extern unsigned char be_byte;
extern _Thread_local long be_thread;
extern int (*be_row)[];
extern const short be_short, *be_pointer;
extern int be_open[4];

int be_sizes[] = {
    sizeof be_long, sizeof be_double, sizeof be_string[0], sizeof be_array, sizeof be_byte, sizeof be_thread, sizeof be_short, sizeof be_open,
};
int be_types[] = {
    _Generic(be_long, long: 1, default: 2),
    _Generic(&be_array, int (*)[3]: 1, default: 2),
    _Generic(&be_row, int (**)[7]: 1, default: 2),
    _Generic(be_byte, unsigned char: 1, default: 2),
};
long *be_long_at = &be_long;
int *be_second = be_array + 1;

long block_extern_long(void)
{
    return be_long;
}

int block_extern_values(long* out)
{
    int n = 0;
    block_extern_first();
    be_double /= 4;
    PUT(block_extern_long());
    PUT(be_double * 100);
    PUT(be_string[1]);
    PUT(be_array[2]);
    PUT(be_byte);
    PUT(be_thread);
    PUT(be_short);
    PUT(be_open[2]);
    PUT(*be_long_at);
    PUT(*be_second);
    PUT((*be_row)[1]);
    PUT(*be_pointer);
    for (int i = 0; i < (int)(sizeof be_sizes / sizeof be_sizes[0]); i += 1)
    {
        PUT(be_sizes[i]);
    }
    for (int i = 0; i < (int)(sizeof be_types / sizeof be_types[0]); i += 1)
    {
        PUT(be_types[i]);
    }
    return n;
}
