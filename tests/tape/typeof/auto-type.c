// __auto_type at file scope, in blocks, in a for statement's head and in statement expressions (#4249).
#define MAX(a, b) ({ __auto_type a_ = (a); __auto_type b_ = (b); a_ > b_ ? a_ : b_; })

__auto_type file_value = 40L;
__auto_type file_char = 'c';                    // int
__typeof__(file_value + 1) file_sum = 2;

static const short shorts[3] = { 7, 8, 9 };

long run(long x)
{
    __auto_type n = x * 3;                      // long
    __auto_type u = 2u;                         // unsigned int
    __auto_type d = x / 2.0;                    // double
    __auto_type p = shorts;                     // const short*, the array converted
    __auto_type s = "abcd";                     // char*
    const long k = 5;
    __auto_type unqualified = k;                // long: the qualifier dropped
    unqualified += 1;
    long total = 0;
    for (__auto_type i = 0; i < 4; i++)
    {
        total += i * (long)sizeof(i);
    }
    __auto_type m = MAX(x, 3L);
    __auto_type nested = ({ __auto_type inner = m * 2; inner + 1; });
    return n + u + (long)(d * 2) + p[2] + s[1] + unqualified + total + m + nested + file_value + file_char + file_sum +
           (long)sizeof(file_char) * 1000 + (long)sizeof(u) * 10000 + (long)sizeof(d) * 100000;
}
