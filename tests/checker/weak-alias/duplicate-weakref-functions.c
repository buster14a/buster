static int target_a(int n) { return n + 7; }
static int target_b(int n) { return n + 11; }
static int same(int) __attribute__((weakref("target_a"), weakref("target_a")));
static int different(int) __attribute__((weakref("target_b"), weakref("target_a")));
static int bare(int) __attribute__((weakref, weakref("target_a"), weakref("target_b")));
static int split(int) __attribute__((weakref())) __attribute__((weakref("target_a"))) __attribute__((weakref("target_b")));
[[gnu::weakref("target_a"), gnu::weakref("target_b")]] static int standard(int);
__attribute__((weakref("target_a"))) static int prefix(int) __attribute__((weakref, weakref("target_b")));
__attribute__((weakref)) __attribute__((alias("target_a"))) static int complete_prefix(int) __attribute__((weakref("target_b")));
int run(int n)
{
    int (*pointer)(int) = different;
    return same(n) + pointer(n) * 2 + bare(n) * 3 + split(n) * 5 + standard(n) * 7 + prefix(n) * 11 + complete_prefix(n) * 13;
}
