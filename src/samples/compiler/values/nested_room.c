// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// A record whose first member is another record with 28 members, which are read when the size is asked for: they fill the table of members
// up to four entries, and the outer record's seven others come behind them. Written past the end, they changed the types of these arrays.
extern char bytes[11];
extern short rows[13][3];
extern int words[17];
extern char lines[19][5];
struct inner
{
    int a00, a01, a02, a03, a04, a05, a06, a07, a08, a09;
    int a10, a11, a12, a13, a14, a15, a16, a17, a18, a19;
    int a20, a21, a22, a23, a24, a25, a26, a27;
};
struct outer
{
    struct inner first;
    int b0;
    int b1;
    int b2;
    int b3;
    int b4;
    int b5;
    int b6;
};

int nested_room_sum(const struct outer* o)
{
    return o->first.a27 + 10 * o->b0 + 100 * o->b3 + 1000 * o->b6;
}

int nested_room_fill(int seed)
{
    struct outer o = { .first.a27 = seed, .b0 = seed + 1, .b3 = seed + 2, .b6 = seed + 3 };
    return nested_room_sum(&o);
}

unsigned long nested_room_size(int which)
{
    return which == 0 ? sizeof bytes : which == 1 ? sizeof rows : which == 2 ? sizeof words : which == 3 ? sizeof lines : sizeof(struct outer);
}

long nested_room_step(int row)
{
    return (char*)rows[row] - (char*)rows + 1000 * (lines[row] - (char*)lines);
}

char bytes[11];
short rows[13][3];
int words[17];
char lines[19][5];
