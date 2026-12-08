// Types' constants the folder leaves to the expression's engine (#4244): _Generic, type names with declarators,
// joined and wide string literals, a function's size and alignment, a floating constant a cast makes an integer, a zero
// bound, and a constant inside a cast's type inside an expression (one engine inside another).
int f(int);
enum
{
    GENERIC = _Generic(0, int: 3, default: 9),
    POINTER = sizeof(int (*)(int)),
    MATRIX = sizeof(int[2][3]),
    POINTERS = sizeof(struct node *[4]),
    JOINED = sizeof("ab" "cd"),
    WIDE = sizeof(L"hi"),
    FUNCTION_SIZE = sizeof f,
    FUNCTION_ALIGN = __alignof__(f),
    FUNCTION_TYPE_ALIGN = __alignof__(int(void)),
    CAST = (int)2.75 + (int)sizeof(1.0),
    ZERO = sizeof(int[0]) + 1,
    UNPROTOTYPED = _Generic((int (*)(double))0, int (*)(): 1, default: 2),
    PROMOTED = _Generic((int (*)(float))0, int (*)(): 1, default: 2),
};
static long table[_Generic((char)0, char: 5, default: 1) + MATRIX / 8];
typedef char check[GENERIC == 3 && _Generic(1u, unsigned: 1, default: 0) ? 1 : -1];

long run(long x)
{
    long values[3] = { x, x + 1, x + 2 };
    long (*rows)[_Generic(x, long: 3, default: 1)] = (long (*)[_Generic(0, int: 3, default: 1)])values;
    const long sum = rows[0][0] + rows[0][1] + rows[0][2];
    const long size = (long)sizeof(long[_Generic(x, long: 2, default: 7)]);
    const long sizes = GENERIC + POINTER * 10 + MATRIX * 100 + POINTERS * 1000 + JOINED * 100000 + WIDE * 1000000;
    const long gnu = FUNCTION_SIZE + FUNCTION_ALIGN * 10 + FUNCTION_TYPE_ALIGN * 100 + CAST * 1000 + ZERO * 100000;
    const long compatible = UNPROTOTYPED * 10 + PROMOTED;
    return sum + size * 7 + (long)sizeof(table) * 11 + (long)sizeof(check) * 13 + sizes * 17 + gnu * 19 + compatible * 23;
}
