// Forms beside #4333's warnings that the full pipeline and clang compile silently: the tape path takes them with
// warnings enabled (test-tape's run case, and the differential over tests/).
static int *null_arms(int c, int *a)
{
    return c ? a : 0;
}

static int *null_first(int c, int *a)
{
    return c ? 0 : a;
}

static int *null_cast(int c, int *a)
{
    return c ? a : (int *)0;
}

static int *constant_arms(int *a)
{
    return 1 ? a : 0;
}

static int *wide_cast(long x)
{
    return (int *)x;
}

static int *constant_cast(void)
{
    return (int *)16;
}

static int *bool_cast(_Bool b)
{
    return (int *)b;
}

static unsigned unsigned_negate(void)
{
    return -(0u - 2147483647u - 1u);
}

static long wide_negate(void)
{
    return -(-2147483647L - 1);
}

static unsigned long sizeof_negate(void)
{
    return sizeof(-(-2147483647 - 1));
}

static unsigned long sizeof_array(void)
{
    int a[4];
    return sizeof(a) + 0;
}

static unsigned long sizeof_element(void)
{
    int a[4];
    return sizeof(*(a + 1));
}

static unsigned long sizeof_difference(void)
{
    int a[4];
    return sizeof(a - a);
}

// A postfix operator takes the sum's parentheses (#4604): Lua's ldump.c's dumpVector, `sizeof((buff + DIBS - n)[0])`.
static unsigned long sizeof_subscript(long n)
{
    char buff[8];
    return sizeof((buff + 8 - n)[0]);
}

static unsigned long sizeof_subscript_bare(void)
{
    short a[4];
    return sizeof (a + 1)[0];
}

struct pair
{
    int x;
    char y;
};

static unsigned long sizeof_member(void)
{
    struct pair p[2];
    return sizeof((p + 1)->y);
}

// A later + of the sum's pointer: clang reads only the outer operator, whose operand is no array.
static unsigned long sizeof_later_sum(void)
{
    short a[4];
    return sizeof(a + 0 + 1);
}

long run(long x)
{
    int k = 0;
    long sum = 0;
    sum += null_arms((int)x, &k) == &k;
    sum += null_first((int)x, &k) == 0;
    sum += null_cast(0, &k) == 0;
    sum += constant_arms(&k) == &k;
    sum += (long)wide_cast(x);
    sum += (long)constant_cast();
    sum += (long)bool_cast(x != 0);
    sum += unsigned_negate();
    sum += wide_negate();
    sum += (long)sizeof_negate();
    sum += (long)sizeof_array();
    sum += (long)sizeof_element();
    sum += (long)sizeof_difference();
    sum += (long)sizeof_subscript(x);
    sum += (long)sizeof_subscript_bare();
    sum += (long)sizeof_member();
    sum += (long)sizeof_later_sum();
    return sum;
}
