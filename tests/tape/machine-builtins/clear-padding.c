// __builtin_clear_padding (#4253): zeroes only the padding bytes and bits of
// the object (holes, trailing padding, bit-field storage, nested records,
// arrays, a long double's tail), leaving every member byte as it was. Objects
// are filled with 0xff bytes first, then dumped byte by byte.
static unsigned long h;
static void mix(long v)
{
    h = (h ^ (unsigned long)v) * 1099511628211UL;
}
static void fill(void *p, unsigned long n)
{
    unsigned char *b = p;
    for (unsigned long i = 0; i < n; i += 1)
    {
        b[i] = 0xff;
    }
}
static void dump(const void *p, unsigned long n)
{
    const unsigned char *b = p;
    for (unsigned long i = 0; i < n; i += 1)
    {
        mix(b[i]);
    }
}
struct S
{
    char c;
    int i;
};
struct T
{
    int i;
    char c;
};
struct Q
{
    int i;
    long l;
};
struct N
{
    struct S s;
    char c;
};
struct B
{
    unsigned a : 3;
    unsigned b : 5;
    char c;
};
struct B2
{
    unsigned a : 3;
};
struct Z
{
    unsigned : 3;
    unsigned b : 5;
    unsigned : 0;
    char c;
};
struct W
{
    unsigned a : 3;
    unsigned : 5;
    char c;
};
union U
{
    struct
    {
        char c;
        int i;
    } s;
    char b[8];
};
union U2
{
    struct
    {
        char c;
        int i;
    } s;
    long l;
};
struct P
{
    char c;
    int i;
} __attribute__((packed));
struct LD
{
    char c;
    long double l;
};
struct CX
{
    char c;
    double _Complex z;
};
struct E
{
    char c;
    enum
    {
        E1 = 1
    } e;
};
typedef int vi4 __attribute__((vector_size(16)));
struct V
{
    char c;
    vi4 v;
};
static struct S gs;
static struct S big[3000];
static void clear_s(struct S *p)
{
    __builtin_clear_padding(p);
}
long run(long n)
{
    struct S s;
    fill(&s, sizeof s);
    s.c = 0x11;
    s.i = 0x22334455;
    __builtin_clear_padding(&s);
    dump(&s, sizeof s);
    struct S sa[3];
    fill(sa, sizeof sa);
    sa[1].c = 0x22;
    sa[2].i = 0x01020304;
    __builtin_clear_padding(&sa);
    dump(sa, sizeof sa);
    struct T t;
    fill(&t, sizeof t);
    t.i = 0x0a0b0c0d;
    t.c = 0x33;
    __builtin_clear_padding(&t);
    dump(&t, sizeof t);
    struct Q q;
    fill(&q, sizeof q);
    __builtin_clear_padding((struct Q *)(void *)&q);
    dump(&q, sizeof q);
    struct N nn;
    fill(&nn, sizeof nn);
    clear_s(&nn.s);
    dump(&nn.s, sizeof nn.s);
    __builtin_clear_padding(&nn);
    dump(&nn, sizeof nn);
    struct B b;
    fill(&b, sizeof b);
    __builtin_clear_padding(&b);
    dump(&b, sizeof b);
    struct B2 b2;
    fill(&b2, sizeof b2);
    b2.a = 7;
    __builtin_clear_padding(&b2);
    dump(&b2, sizeof b2);
    struct Z z;
    fill(&z, sizeof z);
    __builtin_clear_padding(&z);
    dump(&z, sizeof z);
    struct W w;
    fill(&w, sizeof w);
    __builtin_clear_padding(&w);
    dump(&w, sizeof w);
    union U u;
    fill(&u, sizeof u);
    __builtin_clear_padding(&u);
    dump(&u, sizeof u);
    union U2 u2;
    fill(&u2, sizeof u2);
    __builtin_clear_padding(&u2);
    dump(&u2, sizeof u2);
    struct P p;
    fill(&p, sizeof p);
    __builtin_clear_padding(&p);
    dump(&p, sizeof p);
    struct LD ld;
    fill(&ld, sizeof ld);
    __builtin_clear_padding(&ld);
    dump(&ld, sizeof ld);
    long double l;
    fill(&l, sizeof l);
    __builtin_clear_padding(&l);
    dump(&l, sizeof l);
    struct CX cx;
    fill(&cx, sizeof cx);
    __builtin_clear_padding(&cx);
    dump(&cx, sizeof cx);
    struct E e;
    fill(&e, sizeof e);
    e.e = E1;
    __builtin_clear_padding(&e);
    dump(&e, sizeof e);
    struct V v;
    fill(&v, sizeof v);
    __builtin_clear_padding(&v);
    dump(&v, sizeof v);
    volatile struct S vs;
    fill((void *)&vs, sizeof vs);
    __builtin_clear_padding(&vs);
    {
        const volatile unsigned char *vb = (const volatile unsigned char *)&vs;
        for (unsigned long i = 0; i < sizeof vs; i += 1)
        {
            mix(vb[i]);
        }
    }
    fill(&gs, sizeof gs);
    gs.c = 0x44;
    __builtin_clear_padding(&gs);
    dump(&gs, sizeof gs);
    fill(big, sizeof big);
    big[2999].c = 0x55;
    __builtin_clear_padding(&big);
    dump(big, sizeof big);
    mix(n);
    return (long)(h >> 1);
}
