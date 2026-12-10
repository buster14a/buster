// __auto_type's declarators (#4622): pointers (a const one among them) and a pointer to a function around it,
// parentheses around the name or its pointers nested, several suffixes after them, several declarators that deduce
// one type, a later declarator naming an earlier one's object, attributes and _Alignas before it, and names of its
// object's spelling that aren't its object (#4623).
static long counter = 3;
static long twice(long v) { return v * 2; }
static long* counter_address(void) { return &counter; }
static void reset(long* p) { counter += *p; }

_Alignas(16) __auto_type file_aligned = 7L;
__auto_type *file_pointer = &counter, *file_other = &file_aligned;

struct pair { long m; long r; };

long run(long x)
{
    long y = x + 1;
    const double d = 2.5;
    __auto_type *p = &y;                        // long*
    __auto_type **pp = &p;                      // long**
    __auto_type const *q = &d;                  // const double*
    __auto_type *restrict r1 = &y;
    __auto_type *const cp = &y;                 // long* const
    __auto_type (*pp2) = &p;                    // long**
    __auto_type (plain) = x * 2;                // long
    __auto_type (*fp)(long) = twice;            // long (*)(long)
    __auto_type (*(*fp2))(long) = &fp;          // long (**)(long)
    __auto_type *(*getter)(void) = counter_address;
    long values[3] = { 1, 2, 3 };
    __auto_type (*row)[3] = &values;            // long (*)[3]
    double matrix[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } };
    __auto_type (*mp)[2][3] = &matrix;          // double (*)[2][3]
    __auto_type a = x, b = x * 2;               // long, long
    const __auto_type c = 3, e = 4;             // const int
    __auto_type arr = values, at = &values[1];  // long*, long*
    __auto_type *pa = &y, *pb = &x;             // long*, long*
    __auto_type named = x * 3, named_next = named + 1, named_last = named_next + 1;
    __auto_type *np = &y, *nq = np;               // long*, long*
    __auto_type *pa_addr = &pa;                   // long**
    __auto_type rr = values, rs = rr + 1;         // long*, long*
    __auto_type (*fp_again)(long) = fp;           // long (*)(long)
    _Alignas(32) __auto_type aligned = x * 1.5;
    __attribute__((unused)) static __auto_type kept = 11;
    long total = 0;
    {
        __attribute__((cleanup(reset))) __auto_type cleaned = x;
        total += cleaned;
    }
    // (#4623: the inner r is its own object; m and r name members.)
    __auto_type r = ({ __auto_type r = x * 2; r + 1; });
    struct pair s = { x, x + 5 };
    __auto_type *sp = &s;                       // struct pair*
    __auto_type m = s.m + s.r;
    __auto_type m_next = m + 1;
    __auto_type s_copy = s, s_again = s_copy;
    __auto_type inner = ({ __auto_type *ip = &y; __auto_type (*ifp)(long) = twice; *ip + ifp(1); });
    __auto_type inner2 = ({ __auto_type (*ip2) = &y; __auto_type (iv) = x; *ip2 + iv; });
    for (__auto_type *hp = values; hp < values + 2; hp++)
    {
        total += *hp;
    }
    total += *p + **pp + (long)(*q * 2) + *r1 + *cp + **pp2 + plain + fp(x) + (**fp2)(x) + *getter() + (*row)[2] + (long)((*mp)[1][2] * 10) + a + b + c + e + arr[0] + *at + *pa + *pb;
    total += named + named_next + named_last + *np + *nq + **pa_addr + *rr + *rs + fp_again(x) + m_next;
    total += (long)aligned + kept + r + m + inner + inner2 + sp->r + file_aligned + *file_pointer + *file_other;
    total += s_again.r;
    total += (long)sizeof(*q) * 1000 + (long)sizeof(c) * 10000 + (long)sizeof(*row) * 100000 + (long)sizeof((*mp)[0]) * 1000000 + (long)(((unsigned long)&aligned & 31) == 0) * 10000000;
    return total * 100 + counter;
}
