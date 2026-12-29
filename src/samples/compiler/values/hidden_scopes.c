// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
// Declarations of the file that the engine reads at their first use, inside of a function that has names of its own. The function's names are
// hidden for that long, and are back behind it, though the declaration's parameter lists name tags that nothing has declared, which end with
// the list (C17 6.2.1p4), or need another declaration that is read the same way (#6202, T4).
// hidden_scopes_main.c prints the values; the values suite builds it with clang.

#define PUT(e) (out[n] = (long)(e), n += 1)

int hs_takes(struct hs_first *a, struct hs_second *b);

struct hs_holder
{
    int (*call)(struct hs_first *, struct hs_third *);
    int count[3];
};

struct hs_outer
{
    int (*call)(struct hs_fourth *, char (*)[sizeof(struct hs_holder)]);
    struct hs_holder inner[2];
};

int hs_nests(struct hs_fifth *a, char (*b)[sizeof(struct hs_outer)]);
long hs_wide(long a);
long hs_narrow(short a, char b);

// A block reads the file's prototype of a name that is a variable or a parameter around it, which means the same again behind the block.
static int hs_variable(int a)
{
    int hs_wide = 5;
    {
        long hs_wide(long);
        a += (int)hs_wide(a);
    }
    return a + hs_wide;
}

static int hs_parameter(int hs_narrow, int a)
{
    {
        long hs_narrow(short, char);
        a += (int)hs_narrow((short)a, (char)a);
    }
    return a * 100 + hs_narrow;
}

// The file's prototype stands behind these, so only the block's own declaration says how they call the function.
static inline int hs_inline_before(int a)
{
    long hs_late(short);
    return (int)hs_late(a + 65536);
}

static int hs_queued_before(int a)
{
    extern long hs_late(short), (*hs_late_type(void))(short);
    return (int)hs_late(a + 65536) + (hs_late_type() == hs_late);
}

typedef short hs_short;
long hs_late(hs_short a);
long (*hs_late_type(void))(hs_short);

static inline int hs_inline(struct hs_sixth *a)
{
    struct hs_local
    {
        char bytes[11];
    };
    return a == 0 ? (int)sizeof(struct hs_local) : 0;
}

static int hs_calls(long *out, int n)
{
    struct hs_local
    {
        char bytes[7];
    };
    enum
    {
        HS_LOCAL = 5
    };
    int variable = 3;
    PUT(hs_takes(0, 0));
    PUT(sizeof(struct hs_local) * 100 + HS_LOCAL * 10 + variable);
    struct hs_later
    {
        char bytes[9];
    };
    PUT(hs_nests(0, 0));
    PUT(sizeof(struct hs_local) * 100 + sizeof(struct hs_later) * 10 + variable);
    PUT(hs_inline(0));
    PUT(sizeof(struct hs_local) * 100 + sizeof(struct hs_later) * 10 + HS_LOCAL);
    return n;
}

static int hs_members(long *out, int n)
{
    struct hs_first
    {
        char bytes[6];
    };
    struct hs_local
    {
        char bytes[2];
    };
    {
        struct hs_first
        {
            char bytes[4];
        };
        struct hs_outer whole;
        PUT(sizeof whole.inner / sizeof whole.inner[0].count);
        PUT(sizeof(struct hs_first) * 10 + sizeof(struct hs_local));
    }
    PUT(sizeof(struct hs_first) * 10 + sizeof(struct hs_local));
    return n;
}

int hidden_scopes_values(long *out);
int hidden_scopes_values(long *out)
{
    int n = hs_members(out, 0);
    n = hs_calls(out, n);
    PUT(hs_variable(7));
    PUT(hs_parameter(4, 9));
    PUT(hs_inline_before(4));
    PUT(hs_queued_before(5));
    return n;
}
