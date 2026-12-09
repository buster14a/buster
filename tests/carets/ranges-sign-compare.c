// -Wsign-compare's operands, highlighted on either side of the operator's caret inside their parentheses
// (AnalyzeComparison's IgnoreParenImpCasts, #4675): names, arithmetic, members, elements, casts, a conditional, macro
// bodies and arguments, and a comparison over three lines.
typedef unsigned long size_t;
struct S { int a; unsigned b; int *p; };
#define N(x) (x)
#define CMP(a, b) ((a) < (b))
int f(long z, size_t l, struct S *s, int *v, int i)
{
    int r = 0;
    r += z < l;
    r += (z) < (l);
    r += ((z)) <= ((l));
    r += z + 1 < l * 2;
    r += s->a < s->b;
    r += v[i] < l;
    r += (int)l < s->b;
    r += -z < l;
    r += N(z) < N(l);
    r += CMP(z, l);
    r += (i ? z : 1) == l;
    r += z
         <
         l;
    r += *v != sizeof(int);
    r += z >= (unsigned)i;
    r += i < s->b ? 1 : 2;
    r += (s->a = 3) < l;
    r += !i + z < l;
    r += i++ <= s->b;
    return r;
}
