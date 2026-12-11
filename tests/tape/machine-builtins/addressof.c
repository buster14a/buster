// __builtin_addressof (#4253): the address of its operand as & takes it,
// without the operand's value being read: of a dereferenced pointer, a
// member, an array (a pointer to the array, not decayed), a function, a
// string literal, a compound literal and a void dereference.
static unsigned long h;
static void mix(long v)
{
    h = (h ^ (unsigned long)v) * 1099511628211UL;
}
struct S
{
    char c;
    int i;
};
static int gi;
static long gl;
static enum
{
    E1 = 3
} gev;
static struct S gs;
static int fn(int x)
{
    return x * 3 + 1;
}
static long diff_of(long *p)
{
    return __builtin_addressof(*p) - p;
}
static long member_diff(struct S *p)
{
    return __builtin_addressof(p->i) - (int *)&p->c - 4;
}
static long array_param(int a[3])
{
    return __builtin_addressof(a) == &a;
}
long run(long n)
{
    gl = n + 10;
    long *px = __builtin_addressof(gl);
    mix(*px == gl);
    *px += 5;
    mix(gl);
    mix(__builtin_addressof((gl)) == px);
    mix(diff_of(px));
    long lx[1];
    lx[0] = n + 20;
    long (*plx)[1] = __builtin_addressof(lx);
    mix((*plx)[0]);
    mix(__builtin_addressof(lx[0]) == lx);
    struct S s;
    s.c = 7;
    s.i = 42;
    int *pm = __builtin_addressof(s.i);
    mix(*pm);
    struct S *ps = __builtin_addressof(s);
    mix(ps->i == *pm);
    mix(member_diff(&s));
    gs.i = 9;
    mix(*__builtin_addressof(gs.i));
    mix(__builtin_addressof(gs) == &gs);
    int a[4];
    a[0] = 1;
    a[1] = 2;
    a[2] = 3;
    a[3] = 4;
    int (*pa)[4] = __builtin_addressof(a);
    mix((*pa)[3]);
    mix(__builtin_addressof(a[2]) == &a[2]);
    mix(__builtin_addressof(a) == &a);
    mix(array_param(a));
    mix(__builtin_addressof(gi) == &gi);
    gi = 1234;
    mix(*__builtin_addressof(gi));
    mix(__builtin_addressof(fn) == &fn);
    mix(__builtin_addressof(*&fn) == &fn);
    mix((*__builtin_addressof(fn))(5));
    char (*pt)[4] = __builtin_addressof("abc");
    mix((*pt)[1]);
    int *pc = __builtin_addressof((int){ 42 });
    mix(*pc);
    void *pv = __builtin_addressof(*(void *)px);
    mix(pv == (void *)px);
    volatile int vx;
    vx = 55;
    volatile int *pvx = __builtin_addressof(vx);
    mix(*pvx);
    gev = E1;
    mix(*__builtin_addressof(gev));
    mix((long)sizeof(__builtin_addressof(a)) == (long)sizeof(int *));
    mix(_Generic(__builtin_addressof(a), int (*)[4] : 1, default : 0));
    mix(_Generic(__builtin_addressof(gl), long * : 1, default : 0));
    mix(n);
    return (long)(h >> 1);
}
