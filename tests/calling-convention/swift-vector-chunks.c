// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

typedef int Eight __attribute__((vector_size(32)));
typedef int Sixteen __attribute__((vector_size(64)));
typedef int ThirtyTwo __attribute__((vector_size(128)));
typedef unsigned __int128 Word;
typedef Word TwoWords __attribute__((vector_size(32)));
struct Pair { Eight v; };
struct Four { Sixteen v; };
struct Indirect { ThirtyTwo v; };
struct Integers { TwoWords v; };
struct Demoted { double a; Eight v; _Float16 h; };
#define SYNC __attribute__((swiftcall, noinline))
#define ASYNC __attribute__((swiftasynccall, noinline))

SYNC struct Pair pair(double, double, double, double, double, double, double, struct Pair, struct Pair);
ASYNC struct Four four(struct Four, struct Four);
SYNC struct Indirect indirect(struct Indirect, const struct Indirect *);
SYNC struct Integers integers(long, long, long, long, long, struct Integers, long);

SYNC struct Demoted demote(struct Demoted, struct Demoted);
struct Demoted wrapper(const struct Demoted *, const struct Demoted *);
SYNC struct Demoted kept(struct Demoted, int *);

#ifdef CALLER
int main(void)
{
    struct Pair p = pair(1, 2, 3, 4, 5, 6, 7, (struct Pair){{11, 12, 13, 14, 15, 16, 17, 18}}, (struct Pair){{21, 22, 23, 24, 25, 26, 27, 28}});
    if (p.v[0] != 49 || p.v[3] != 24 || p.v[4] != 18 || p.v[7] != 18)
    {
        return 1;
    }
    struct Four f = four((struct Four){{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}},
                         (struct Four){{21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36}});
    if (f.v[0] != 37 || f.v[3] != 24 || f.v[7] != 36 || f.v[11] != 34 || f.v[15] != 36)
    {
        return 2;
    }
    struct Indirect source = {{2}};
    source.v[15] = 17;
    source.v[31] = 37;
    struct Indirect r = indirect(source, &source);
    if (r.v[0] != 39 || r.v[15] != 17 || r.v[31] != 39 || source.v[0] != 2 || source.v[31] != 37)
    {
        return 3;
    }
    struct Demoted u = {1.5, {10, 11, 12, 13, 14, 15, 16, 17}, 2.25};
    struct Demoted v = {3.5, {20, 21, 22, 23, 24, 25, 26, 27}, 4.5};
    struct Demoted d = demote(u, v);
    struct Demoted w = wrapper(&u, &v);
    if (d.a != 5 || d.v[0] != 37 || d.v[7] != 37 || d.h != 6.75 || w.a != 5 || w.v[0] != 37 || w.v[7] != 37 || w.h != 6.75)
    {
        return 4;
    }
    int cleaned = 0;
    struct Demoted k = kept(u, &cleaned);
    if (cleaned != 1 || k.a != 3.5 || k.v[7] != 24 || k.h != 3.75)
    {
        return 5;
    }
    Word high = ((Word)0x13579bdf1234UL << 72) + 71;
    struct Integers i = integers(1, 2, 3, 4, 5, (struct Integers){{high, high + 100}}, 19);
    return i.v[0] != high + 119 || i.v[1] != high + 15;
}
#else
static void cleanup(int **counter)
{
    **counter += 1;
}

SYNC struct Demoted kept(struct Demoted v, int *count)
{
    int *counter __attribute__((cleanup(cleanup))) = count;
    v.a += 2;
    v.v[7] += 7;
    v.h += 1.5;
    return v;
}

SYNC struct Demoted demote(struct Demoted u, struct Demoted v)
{
    u.a += v.a;
    u.v[0] += v.v[7];
    u.v[7] += v.v[0];
    u.h += v.h;
    return u;
}

struct Demoted wrapper(const struct Demoted *u, const struct Demoted *v)
{
    return demote(*u, *v);
}

SYNC struct Pair pair(double a, double b, double c, double d, double e, double f, double g, struct Pair u, struct Pair v)
{
    v.v[0] += (int)(a + b + c + d + e + f + g);
    v.v[4] = u.v[7];
    v.v[7] = u.v[0] + (int)g;
    return v;
}

ASYNC struct Four four(struct Four u, struct Four v)
{
    v.v[0] += u.v[15];
    v.v[7] += u.v[7];
    v.v[11] += u.v[1];
    return v;
}

SYNC struct Indirect indirect(struct Indirect u, const struct Indirect *original)
{
    u.v[0] += original->v[31];
    u.v[31] += original->v[0];
    return u;
}

SYNC struct Integers integers(long a, long b, long c, long d, long e, struct Integers v, long z)
{
    return (struct Integers){{v.v[1] + z, v.v[0] + (unsigned long)(a + b + c + d + e)}};
}
#endif
