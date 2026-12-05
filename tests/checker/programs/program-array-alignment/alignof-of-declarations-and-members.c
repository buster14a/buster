// __alignof__ of an expression reads the declaration's alignment (#4134), as clang's GetAlignOfExpr and getDeclAlign
// do: a variable's aligned attribute alone, even below its type's; a member's max(attribute, type), capped by the low bit
// of its offset and its record's alignment, or in a packed record the attribute's alone, 1 without one. clang 23's build
// returns n: no answer wrong. run is the issue's reproducer, 4160116081609 from run(5) (it was 8160808080809).
struct __attribute__((packed)) P { char c; long l; };
struct Q { char c; long l __attribute__((aligned(16))); };
struct M { char c; long l __attribute__((packed)); long m __attribute__((packed, aligned(4))); };
struct N { char c; struct { char d; long l __attribute__((aligned(32))); } in; };
struct A { char c; struct { char d; long l; }; };
#pragma pack(push, 2)
struct T { char c; long l; long m __attribute__((aligned(8))); };
#pragma pack(pop)
union U { char c; long l __attribute__((aligned(2))); short s __attribute__((aligned(8))); };
typedef long L4 __attribute__((aligned(4)));
struct L { char c; L4 x; };
struct F { int n; long tail[]; };
static struct P p;
static struct Q q;
static struct M m;
static struct N nested;
static struct A anonymous;
static struct T packed2;
static union U u;
static struct L typed;
static long g16 __attribute__((aligned(16))) = 1;
long g4 __attribute__((aligned(4))) = 2;
// In constant expressions too: arrays' bounds and enumeration constants.
char bound_member[__alignof__(nested.in.l)];
char bound_packed[__alignof__ m.m];
enum { packed_member = __alignof__(p.l), aligned_member = __alignof__((q.l)), aligned_global = __alignof__(g4) };
struct Q make(void)
{
    struct Q r = { 1, 2 };
    return r;
}
static long run(long x)
{
    long l4 __attribute__((aligned(4))) = x;
    long* ptr = &l4;
    long r = 0;
    r = r * 100 + (long)__alignof__(l4);
    r = r * 100 + (long)__alignof__(g16);
    r = r * 100 + (long)__alignof__(p.l);
    r = r * 100 + (long)__alignof__(q.l);
    r = r * 100 + (long)__alignof__(*ptr);
    r = r * 100 + (long)__alignof__(make().l);
    r = r * 100 + (long)__alignof__(x + 1);
    return r + p.c + q.c + g16 + l4 - x;
}
int tested(int n)
{
    struct Q* qp = &q;
    struct N* np = &nested;
    struct F* fp = 0;
    long l2 __attribute__((aligned(2))) = n;
    const unsigned long got[] =
    {
        __alignof__(l2), __alignof__(g4), __alignof__ q.l, __alignof__((q.l)), __alignof__(qp->l), __alignof__(m.l),
        __alignof__(m.m), __alignof__(m.c), __alignof__(nested.in.l), __alignof__(np->in.l), __alignof__((nested.in).l),
        __alignof__(anonymous.l), __alignof__(anonymous.d), __alignof__(packed2.l), __alignof__(packed2.m), __alignof__(u.c),
        __alignof__(u.l), __alignof__(u.s), __alignof__(typed.x), __alignof__(fp->tail), sizeof bound_member,
        sizeof bound_packed, packed_member, aligned_member, aligned_global, __alignof__(__extension__ q.l),
        __alignof__(((void)n, q.l)), __alignof__(p.l + 0),
    };
    const unsigned long want[] = { 2, 4, 16, 16, 16, 1, 4, 1, 32, 32, 32, 8, 1, 2, 2, 1, 8, 8, 4, 8, 32, 4, 1, 16, 4, 16, 8, 8 };
    // The first wrong answer, 1 for the reproducer's and 2 + i for got[i]'s, else 0.
    int wrong = run(n) == 4160116081609 ? 0 : 1;
    for (unsigned i = 0; i < sizeof got / sizeof got[0]; i += 1)
    {
        wrong = wrong == 0 && got[i] != want[i] ? 2 + (int)i : wrong;
    }
    return wrong * 1000 + (int)l2 + m.c + u.c + typed.c + anonymous.c + packed2.c;
}
