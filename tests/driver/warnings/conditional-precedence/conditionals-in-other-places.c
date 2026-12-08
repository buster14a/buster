#define PICK(c, a, b) (c ? a : b)
#define COND(x, y) x + !y
long a(long x, long y) { return PICK(x + !y, x, y); }
long b(long x, long y) { return COND(x, y) ? x : y; }
enum { E = 1 + !0 ? 2 : 3, F = 4 | (1 < 2) ? 5 : 6 };
static const long g = 8 * !0 ? 1 : 2;
int h[2 + !0 ? 3 : 4];
long i(long x, long y) { return sizeof(x + !y ? x : y); }
long j(long x, long y) { return x | !y ? x : y; }
long k(long x, long y) { return E + F + g + h[0] + i(x, y) + j(x, y); }
