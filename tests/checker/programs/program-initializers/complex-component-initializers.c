typedef double _Complex Complex;

struct Pair
{
    int tag;
    Complex value;
};

static Complex global = { 1, 2 };
static struct Pair tagged = { .value = { 3, 4 }, .tag = 5 };
static Complex array[] = { { 6, 7 }, 8, [3] = { 9, 10 } };
static const Complex stored = { 18, 19 };
static Complex copied = stored;
static const long double _Complex stored_extended = { 1.5L, -2.25L };
static long double _Complex copied_extended = stored_extended;
static Complex static_literal = (float _Complex){ 20, 21 };
static double static_part = __imag__ ((Complex){ 22, 23 });

int tested(int n)
{
    static long double _Complex local_static = { 1.5, -2.25 };
    volatile double x = n;
    int real_calls = 0;
    int imag_calls = 0;
    Complex local = { (++real_calls, x), (++imag_calls, -x) };
    struct Pair positional = { 11, { 12, x } };
    struct Pair designated = { .value = { x, 13 }, .tag = 14 };
    Complex automatic[] = { { 15, x }, 16 };
    Complex single_real = { x, };
    Complex single_complex = { local };
    Complex literal = (Complex){ x, 17 };
    float _Complex floats = { x, 16777217 };

    return (real_calls != 1 || imag_calls != 1 ||
            __real__ global != 1 || __imag__ global != 2 ||
            tagged.tag != 5 || __real__ tagged.value != 3 || __imag__ tagged.value != 4 ||
            sizeof(array) != 4 * sizeof(Complex) || __real__ array[0] != 6 || __imag__ array[0] != 7 ||
            __real__ array[1] != 8 || __imag__ array[1] != 0 || array[2] != 0 ||
            __real__ array[3] != 9 || __imag__ array[3] != 10 ||
            __real__ local_static != 1.5L || __imag__ local_static != -2.25L ||
            __real__ local != n || __imag__ local != -n ||
            positional.tag != 11 || __real__ positional.value != 12 || __imag__ positional.value != n ||
            designated.tag != 14 || __real__ designated.value != n || __imag__ designated.value != 13 ||
            sizeof(automatic) != 2 * sizeof(Complex) || __real__ automatic[0] != 15 || __imag__ automatic[0] != n ||
            __real__ automatic[1] != 16 || __imag__ automatic[1] != 0 ||
            __real__ single_real != n || __imag__ single_real != 0 ||
            __real__ single_complex != n || __imag__ single_complex != -n ||
            __real__ literal != n || __imag__ literal != 17 ||
            __real__ copied != 18 || __imag__ copied != 19 ||
            __real__ copied_extended != 1.5L || __imag__ copied_extended != -2.25L ||
            __real__ static_literal != 20 || __imag__ static_literal != 21 || static_part != 23 ||
            __real__ floats != (float)n || __imag__ floats != 16777216.0f) ? 123456 : n;
}
