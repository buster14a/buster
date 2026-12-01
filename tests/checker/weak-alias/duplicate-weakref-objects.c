static int target_a = 7;
static int target_b = 11;
static int same __attribute__((weakref("target_a"), weakref("target_a")));
static int different __attribute__((weakref("target_b"), weakref("target_a")));
static int bare __attribute__((weakref, weakref("target_a"), weakref("target_b")));
static int split __attribute__((weakref())) __attribute__((weakref("target_a"))) __attribute__((weakref("target_b")));
[[gnu::weakref("target_a"), gnu::weakref("target_b")]] static int standard;
int run(int n)
{
    int *pointer = &different;
    same = n;
    return *pointer + bare * 3 + split * 5 + standard * 7;
}
