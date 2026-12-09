// Array sizes whose constant condition skips an operand (#4671). Where the skipped operand isn't a constant (an
// object's name, a call), the size is no integer constant expression: a block's object or typedef is a variable length
// array, evaluated where it is declared, as clang's is. Where every operand is a constant's (an enumerator, sizeof of an
// object, a comparison of them), the size is one, as is any operand inside sizeof; a static initializer may only fold.
int g;
int f(void);
enum { ONE = 1, FOUR = 4 };
static int constant_or[1 || (sizeof(g) != 0)];
static int constant_inside[sizeof(1 || g)];
static int constant_arm[0 ? (int)sizeof g : FOUR];
static int constant_enumerator[0 || ONE];
static int folded = 1 || g;
static int folded_call = 0 && f();

int f(void)
{
    return 9;
}

long run(long x)
{
    g = (int)x;
    int skipped_or[1 || g];
    int skipped_and[(0 && f()) + 3];
    int skipped_arm[1 ? 6 : g];
    int skipped_other[0 ? f() : 5];
    typedef char skipped_type[ONE ? 7 : g + 1];
    long sum = 0;
    for (int i = 0; i < 3; i++)
    {
        skipped_and[i] = i + 1;
        sum += skipped_and[i];
    }
    skipped_or[0] = (int)x;
    skipped_arm[5] = 2;
    skipped_other[4] = 3;
    const long sizes = (long)sizeof skipped_or + (long)sizeof skipped_and * 10 + (long)sizeof skipped_arm * 100 + (long)sizeof skipped_other * 1000 + (long)sizeof(skipped_type) * 10000;
    const long constants = (long)sizeof constant_or + (long)sizeof constant_inside * 10 + (long)sizeof constant_arm * 100 + (long)sizeof constant_enumerator * 1000;
    return sizes * 3 + constants * 7 + sum * 11 + skipped_or[0] * 13 + skipped_arm[5] * 17 + skipped_other[4] * 19 + folded * 23 + folded_call * 29;
}
