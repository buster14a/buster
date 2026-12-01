static int target_a(void) { return 7; }
static int target_b(void) { return 11; }
static int invalid_alias(void) __attribute__((alias(1), weakref("target_a"), weakref("target_b")));
static int invalid_weakref(void) __attribute__((weakref("target_a"), weakref(1), weakref("target_b")));
__attribute__((weakref("target_a"), weakref("target_b"))) static int defined(void) { return 3; }
__attribute__((alias("target_a"), weakref("target_b"), weakref("target_b"))) static int aliased_definition(void) { return 5; }
static int defined_object __attribute__((weakref("target_a"), weakref("target_b"))) = 17;
int later = missing;
