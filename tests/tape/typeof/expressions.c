// typeof of expressions and type names, at a block's declarations, casts, compound literals and sizeof (#4249).
struct pair
{
    int a;
    long b;
};

static long twice(long v)
{
    return v * 2;
}

long run(long x)
{
    __typeof__(x + 1) y = x;                    // long
    __typeof__((char)x) c = 'a';                // char
    __typeof__(c + c) promoted = 300;           // int
    __typeof__(long) named = 2;                 // a type name
    __typeof__(int*) pointer = &promoted;
    const char text[4] = "abc";
    __typeof__(text) copy = "xyz";              // an array's type, not a pointer's
    __typeof__((struct pair){ 1, 2 }) record = { 3, 4 };
    __typeof__(twice) *callee = twice;          // a function's type
    __typeof__(twice(x) + 0.5) half = 1.25;     // double
    __extension__ __typeof__(y * 3) third = 7;
    __typeof__(record.b) member = 11;
    long sizes = (long)sizeof(__typeof__(x + c)) * 100 + (long)sizeof(__typeof__(c)) * 10 + (long)sizeof(__typeof__(copy));
    long casts = (__typeof__(c))(x + 256) + (long)(__typeof__(half))(x) / 2;
    long literal = (__typeof__(record)){ 5, 6 }.b;
    return y + c + promoted + named + *pointer + copy[1] + record.a + callee(x) + (long)(half * 4) + third + member + sizes + casts + literal;
}
