// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Objects and functions that a block declares: they are the file's, whatever stands between (C17 6.2.2p4), have the composite type
// with a declaration that is visible (6.2.7p4), and that type and the name itself end with the block (6.2.1p4) (#6202, T4; #6491).
// Each value depends on which object a name means, on the size that it has there, or on what a call converts its argument to.
// block_linkage_main.c prints them; the values suite builds it with clang. The units that have to be refused are in diag/clauses.txt
// under 6.5.1p2 and 6.7, and in wf_fx_diagnostics as `linked_*`.

#define PUT(e) (out[n] = (long)(e), n += 1)

extern int bl_open[];
int bl_five[5] = { 1, 2, 3, 4, 5 };
static int bl_static = 10;
static long bl_static_rows[3];
int bl_object = 20;
_Thread_local short bl_thread = 30;
int bl_half();
int bl_known(int a);
static int bl_later(int a);
int bl_sum(int (*rows)[]);

// The file leaves the size open, and a block gives it for itself.
static long bl_sizes(void)
{
    long sum = 0;
    {
        extern int bl_open[4];
        sum = sizeof bl_open;
        {
            extern int bl_open[];
            sum = sum * 100 + (long)sizeof bl_open;
            bl_open[3] = 7;
        }
    }
    {
        extern int bl_five[];
        extern long bl_static_rows[];
        sum = (sum * 100 + (long)sizeof bl_five) * 100 + (long)sizeof bl_static_rows;
    }
    return sum * 10 + bl_open[3];
}

// Names of blocks in between.
static long bl_hidden(int bl_object)
{
    long sum = bl_object;
    {
        extern int bl_object;
        sum = sum * 100 + bl_object;
        bl_object += 1;
        {
            char bl_object = 3;
            sum = sum * 10 + bl_object;
            {
                extern int bl_object;
                extern short _Thread_local bl_thread;
                sum = (sum * 100 + bl_object) * 100 + bl_thread;
            }
            sum = sum * 10 + (long)sizeof bl_object;
        }
    }
    {
        static int bl_object = 4;
        sum = sum * 10 + bl_object;
    }
    return sum * 10 + bl_object;
}

static long bl_internal(void)
{
    {
        extern int bl_static;
        bl_static += 5;
    }
    return bl_static;
}

// A function without a prototype in the file has one in a block, and no longer than that.
static long bl_converts(void)
{
    long sum = 0;
    {
        int bl_half(double);
        sum = bl_half(9) * 100;
        {
            int bl_half();
            sum += bl_half(5);
        }
    }
    return sum + bl_half(3.0);
}

static long bl_composite(void)
{
    static int grid[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };
    int bl_sum(int (*rows)[3]);
    int bl_known();
    int bl_known(const int);
    {
        int bl_known = 100;
        {
            int bl_known(int);
            bl_known(1);
        }
        return bl_sum(grid) * 1000 + bl_known;
    }
}

static long bl_calls_static(void)
{
    int bl_later(int);
    return bl_later(6);
}

static int bl_later(int a)
{
    return a * 3;
}

// What only blocks declare, each for itself.
static long bl_first(void)
{
    extern long bl_elsewhere;
    long bl_twice(long);
    bl_elsewhere = 8;
    return bl_twice(4);
}

static long bl_second(void)
{
    extern long bl_elsewhere;
    long bl_twice(long);
    return bl_elsewhere * 100 + bl_twice(bl_elsewhere);
}

// Bodies that are read more than once declare each name once, though every reading makes the struct anew: one that is expanded in its
// callers and also stands on its own, and one that buster-opt reads twice, since it leaves a size of variable length to -O0's code.
static inline __attribute__((always_inline)) long bl_expanded(long a)
{
    struct bl_own
    {
        long value;
    } own = { a };
    long bl_reads(struct bl_own *);
    extern struct bl_own bl_eight;
    return bl_reads(&own) * 10 + bl_eight.value;
}

static long bl_expands(void)
{
    long (*volatile alone)(long) = bl_expanded;
    return (bl_expanded(1) * 100 + bl_expanded(2)) * 100 + alone(3);
}

static long bl_varies(int n)
{
    struct bl_again
    {
        long value;
    } own = { n };
    long bl_reads_too(struct bl_again *);
    extern struct bl_again bl_nine;
    char room[n + 1];
    return (bl_reads_too(&own) * 10 + bl_nine.value) * 10 + (long)sizeof room;
}

// The name is free again behind the block.
static long bl_free(void)
{
    {
        long bl_twice(long);
        extern long bl_elsewhere;
        bl_elsewhere = bl_twice(5);
    }
    typedef short bl_twice;
    enum { bl_elsewhere = 6 };
    return (long)sizeof(bl_twice) * 10 + bl_elsewhere;
}

int block_linkage_values(long *out);
int block_linkage_values(long *out)
{
    int n = 0;
    PUT(bl_sizes());
    PUT(bl_hidden(1));
    PUT(bl_object);
    PUT(bl_internal());
    PUT(bl_converts());
    PUT(bl_composite());
    PUT(bl_calls_static());
    PUT(bl_first());
    PUT(bl_second());
    PUT(bl_free());
    PUT(bl_expands());
    PUT(bl_varies(4));
    PUT(bl_varies(6));
    return n;
}

int bl_open[4];

static long bl_size_behind(void)
{
    extern int bl_open[];
    return sizeof bl_open;
}

long bl_behind(void);
long bl_behind(void)
{
    return bl_size_behind() + bl_open[3];
}
