// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.

#define SWIFT __attribute__((swiftcall,noinline))
#define ASYNC __attribute__((swiftasynccall,noinline))
typedef float Three __attribute__((ext_vector_type(3)));
typedef int Vector __attribute__((vector_size(16)));
union Extended { long double x; double d; };
union Words { Vector v; unsigned long word[2]; };
struct Sparse { unsigned tag:5; _Alignas(64) union Extended u; unsigned end; };
struct Mixed { unsigned tag:2; _Float16 f; long double x; short s; };
struct Odd { char a; double d; long l; float f; } __attribute__((packed));
struct Unaligned { char a; long double x; } __attribute__((packed));
struct V { Three v; };
union Partial { Three v; int tag; };
SWIFT union Partial partial(union Partial, union Partial);
struct Empty {};
struct Bits { unsigned _BitInt(73) b; };
struct Wide { unsigned _BitInt(257) b; };
struct Pair { float f; short s; };
struct Atomic { _Atomic(struct Pair) p; };
struct FieldPacked { char tag; float f __attribute__((packed)); long end; };
struct Flexible { float f; char tail[]; };
SWIFT struct Bits bits(long, long, long, long, long, struct Bits, struct Bits);
SWIFT struct Wide wide(struct Wide, struct Wide);
SWIFT struct Atomic atomic_pair(struct Atomic, struct Atomic);
SWIFT struct FieldPacked packed(struct FieldPacked, float);
SWIFT struct Flexible flexible(struct Flexible, float);
SWIFT struct Sparse sparse(long, long, long, long, long, struct Sparse, struct Sparse);
SWIFT struct Mixed mixed(struct Mixed, const struct Mixed *);
SWIFT struct Odd odd(struct Odd, const struct Odd *);
SWIFT struct Unaligned unaligned(struct Unaligned, const long double *);
ASYNC union Words words(union Words, union Words);
SWIFT struct V vector(struct V, struct V);
SWIFT struct Empty empty(struct Empty, int *);

#ifdef CALLER
int main(void)
{
    const long double precise = 0x1.0000000000000002p0L;
    struct Sparse s = sparse(1,2,3,4,5,(struct Sparse){3,{.x=7},11},(struct Sparse){5,{.x=precise},17});
    if (s.tag != 8 || s.u.x != precise || s.end != 43)
    {
        return 1;
    }
    struct Mixed m = {2, 1.25, precise, 35};
    struct Mixed n = mixed(m, &m);
    if (n.tag != 1 || n.f != 2.5 || n.x != precise || n.s != 70 || m.tag != 2)
    {
        return 2;
    }
    struct Odd o = odd((struct Odd){7,3.5,31,2.25f}, &(struct Odd){11,4.25,41,5.5f});
    if (o.a != 18 || o.d != 7.75 || o.l != 72 || o.f != 7.75f)
    {
        return 3;
    }
    struct Unaligned u = unaligned((struct Unaligned){9,7}, &precise);
    if (u.a != 10 || u.x != precise)
    {
        return 4;
    }
    union Words w = words((union Words){.word={11,19}},(union Words){.word={29,37}});
    if (w.word[0] != 48 || w.word[1] != 48)
    {
        return 5;
    }
    struct V v = vector((struct V){{1,2,3}}, (struct V){{5,7,11}});
    if (v.v[0] != 12 || v.v[1] != 9 || v.v[2] != 8)
    {
        return 6;
    }
    union Partial a = partial((union Partial){.v={1,2,3}}, (union Partial){.v={7,11,13}});
    if (a.v[0] != 14 || a.v[1] != 13 || a.v[2] != 10)
    {
        return 7;
    }
    struct Bits lo = {1}, hi = {((unsigned _BitInt(73))1 << 71) + 7};
    if (bits(1,2,3,4,5,lo,hi).b != hi.b)
    {
        return 8;
    }
    struct Wide big = {((unsigned _BitInt(257))1 << 255) + 9};
    if (wide((struct Wide){1},big).b != big.b)
    {
        return 9;
    }
    struct Pair p1 = {3.5, 23}, p2 = {7.25, 713}, saved;
    struct Atomic a1, a2;
    __builtin_memcpy(&a1, &p1, sizeof(p1));
    __builtin_memcpy(&a2, &p2, sizeof(p2));
    struct Atomic a3 = atomic_pair(a1,a2);
    __builtin_memcpy(&saved, &a3, sizeof(saved));
    if (saved.f != p2.f || saved.s != p2.s)
    {
        return 10;
    }
    struct FieldPacked fp = packed((struct FieldPacked){3,5.25,17}, 2.5);
    if (fp.tag != 3 || fp.f != 7.75 || fp.end != 17 || flexible((struct Flexible){3.5}, 2.75).f != 6.25)
    {
        return 11;
    }
    int calls = 0;
    (void)empty((struct Empty){}, &calls);
    return calls != 1;
}
#else
SWIFT struct Bits bits(long a, long b, long c, long d, long e, struct Bits x, struct Bits y)
{
    return a + b + c + d + e == 15 ? y : x;
}
SWIFT struct Wide wide(struct Wide x, struct Wide y)
{
    return x.b == 1 ? y : x;
}
SWIFT struct Atomic atomic_pair(struct Atomic x, struct Atomic y)
{
    struct Pair p;
    __builtin_memcpy(&p, &x, sizeof(p));
    return p.s == 23 ? y : x;
}
SWIFT struct FieldPacked packed(struct FieldPacked x, float f)
{
    x.f += f;
    return x;
}
SWIFT struct Flexible flexible(struct Flexible x, float f)
{
    x.f += f;
    return x;
}
SWIFT union Partial partial(union Partial u, union Partial v)
{
    return (union Partial){.v={u.v[0]+v.v[2],u.v[1]+v.v[1],u.v[2]+v.v[0]}};
}
SWIFT struct Sparse sparse(long a, long b, long c, long d, long e, struct Sparse u, struct Sparse v)
{
    u.tag += v.tag;
    u.u = v.u;
    u.end += v.end + a + b + c + d + e;
    return u;
}
SWIFT struct Mixed mixed(struct Mixed u, const struct Mixed *p)
{
    u.tag = 1;
    u.f += p->f;
    u.s += p->s;
    return u;
}
SWIFT struct Odd odd(struct Odd u, const struct Odd *v)
{
    return (struct Odd){u.a + v->a, u.d + v->d, u.l + v->l, u.f + v->f};
}
SWIFT struct Unaligned unaligned(struct Unaligned u, const long double *x)
{
    u.a += 1;
    u.x = *x;
    return u;
}
ASYNC union Words words(union Words u, union Words v)
{
    return (union Words){.word={u.word[0] + v.word[1], u.word[1] + v.word[0]}};
}
SWIFT struct V vector(struct V u, struct V v)
{
    return (struct V){{u.v[0]+v.v[2],u.v[1]+v.v[1],u.v[2]+v.v[0]}};
}
SWIFT struct Empty empty(struct Empty unused, int *calls)
{
    *calls += 1;
    return unused;
}
#endif
