// A declaration's own array sizes that the folder leaves to the expression's engine (#4244), read after the declarator:
// _Generic, type names with declarators, joined and wide string literals, a function's size and alignment, a floating
// constant a cast makes an integer, and _Generic's compatibility of a function without a prototype.
int f(int);
static char generic[_Generic(0, int: 3, default: 9)];
static char pointer[sizeof(int (*)(int))];
static char matrix[sizeof(int[2][3])];
static char joined[sizeof("ab" "cd")];
static char wide[sizeof(L"hi")];
static char function_size[sizeof f];
static char function_align[__alignof__(f)];
static char function_type_align[__alignof__(int(void))];
static char cast[(int)2.75 + (int)sizeof(1.0)];
static char unprototyped[_Generic((int (*)(double))0, int (*)(): 1, default: 2)];
static char promoted[_Generic((int (*)(float))0, int (*)(): 1, default: 2)];
typedef char check[_Generic(1u, unsigned: 1, default: -1)];
extern long table[_Generic((char)0, char: 5, default: 1)];
long table[sizeof table / sizeof table[0]] = { 1, 2, 3, 4, 5 };

long run(long x)
{
    long block[_Generic(x, long: 4, default: 1)] = { x, x + 1, x + 2, x + 3 };
    char size, *pointers[sizeof(struct node *[2]) / sizeof(void *)];
    pointers[0] = &size;
    pointers[1] = &size;
    const long sizes = (long)sizeof generic + (long)sizeof pointer * 10 + (long)sizeof matrix * 100 + (long)sizeof joined * 1000 + (long)sizeof wide * 10000;
    const long gnu = (long)sizeof function_size + (long)sizeof function_align * 10 + (long)sizeof function_type_align * 100 + (long)sizeof cast * 1000;
    const long compatible = (long)sizeof unprototyped * 10 + (long)sizeof promoted + (long)sizeof(check) * 100;
    long sum = 0;
    for (long i = 0; i < 5; i++)
    {
        sum += table[i];
    }
    return sizes * 7 + gnu * 11 + compatible * 13 + block[0] + block[3] * 17 + sum * 19 + (pointers[0] == pointers[1]) + (long)sizeof pointers * 23;
}
