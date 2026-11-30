unsigned source(unsigned);
typedef __typeof__(source(1)) Result;
Result result = 3;

unsigned test(Result (*function)(unsigned))
{
    typeof((function)(result)) local = 2;
    return local + result;
}
