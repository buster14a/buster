// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// GNU label addresses and differences in thread-local and shared static objects of one function (#5850, #5857). The
// relocations of .data and .tdata have the same indexes in their tables, and a later initializer replaces elements of
// each, which moves the table's last relocation. tls_label_main.c prints the walks.

// Each step is an index in the table, whose null elements it skips; 3 ends the walk.
long tl_tls_replaced(const unsigned char* ops)
{
    static void* shared[4] = { &&one, &&two, &&three, &&end };
    static _Thread_local void* mine[4] = { &&one, &&two, &&three, &&end, [0] = 0 };
    long v = 0;
    long same = (mine[0] == 0) + (mine[1] == shared[1]) * 2 + (mine[2] == shared[2]) * 4 + (mine[3] == shared[3]) * 8;
    goto *shared[*ops++];
one:
    v = v * 10 + 1;
    goto *shared[*ops++];
two:
    v = v * 10 + 2;
    goto *(mine[*ops] ? mine[*ops++] : shared[*ops++]);
three:
    v = v * 10 + 3;
    goto *shared[*ops++];
end:
    return v * 100 + same;
}

long tl_shared_replaced(const unsigned char* ops)
{
    static _Thread_local void* mine[4] = { &&one, &&two, &&three, &&end };
    static void* shared[4] = { &&one, &&two, &&three, &&end, [1] = 0, [0] = &&three };
    long v = 0;
    long same = (shared[0] == mine[2]) + (shared[1] == 0) * 2 + (shared[2] == mine[2]) * 4 + (shared[3] == mine[3]) * 8;
    goto *mine[*ops++];
one:
    v = v * 10 + 1;
    goto *mine[*ops++];
two:
    v = v * 10 + 2;
    goto *mine[*ops++];
three:
    v = v * 10 + 3;
    goto *(shared[*ops] ? shared[*ops++] : mine[*ops++]);
end:
    return v * 100 + same;
}

// Differences beside addresses, in both kinds of object, replaced by each other.
long tl_differences(const unsigned char* ops)
{
    static _Thread_local struct
    {
        void* base;
        long off[4];
        int narrow[4];
    } mine = { &&one, { &&one - &&one, &&two - &&one, 0, &&end - &&one, [2] = &&three - &&one }, { 1, &&two - &&one, 3, &&one - &&two, [1] = 7 } };
    static struct
    {
        void* base;
        long off[4];
    } shared = { &&two, { 5, &&two - &&one, &&three - &&one, &&end - &&one, [0] = &&one - &&one }, .base = &&one };
    static _Thread_local long lone = &&two - &&one;
    long v = 0;
    long same = mine.base == shared.base;
    for (int i = 0; i < 4; i += 1)
    {
        same = same * 2 + (mine.off[i] == shared.off[i]);
    }
    same = same * 2 + (lone == shared.off[1]);
    same = same * 2 + (mine.narrow[3] == -lone);
    same = same * 100 + mine.narrow[0] + mine.narrow[1] + mine.narrow[2];
    goto *(mine.base + mine.off[*ops++]);
one:
    v = v * 10 + 1;
    goto *(shared.base + shared.off[*ops++]);
two:
    v = v * 10 + 2;
    goto *(mine.base + mine.off[*ops++]);
three:
    v = v * 10 + 3;
    goto *(mine.base + mine.off[*ops++]);
end:
    return v * 100000 + same;
}
