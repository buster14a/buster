static int target_a(int n) { return n + 7; }
static int target_b(int n) { return n + 11; }
static int same(int) __attribute__((weakref("target_a"), weakref("target_a")));
static int different(int) __attribute__((weakref("target_b"), weakref("target_a")));
static int bare(int) __attribute__((weakref, weakref("target_a"), weakref("target_b")));
static int split(int) __attribute__((weakref())) __attribute__((weakref("target_a"))) __attribute__((weakref("target_b")));
static int alias_first(int) __attribute__((alias("target_a"), weakref("target_b")));
static int external(int) __attribute__((weakref("external_helper"), weakref("missing_duplicate_target")));
static int absent(void) __attribute__((weakref("missing_duplicate_target"), weakref("external_helper")));
static int storage_a = 17;
static int storage_b = 31;
static int object __attribute__((weakref("storage_a"), weakref("storage_b")));
static int pointer_object __attribute__((weakref, weakref("storage_b"), weakref("storage_a")));
static int external_object __attribute__((weakref("external_data"), weakref("missing_duplicate_object")));
int tested(int n)
{
    int (*pointer)(int) = different;
    object = n;
    int *data = &pointer_object;
    return same(n) + pointer(n) * 2 + bare(n) * 3 + split(n) * 5 + alias_first(n) * 7 + external(n) * 11 +
           (absent != 0) * 13 + object * 17 + *data * 19 + external_object * 23;
}
