static int target_a(void) { return 7; }
static int target_b(void) { return 11; }
static int alias_first(void) __attribute__((alias("target_a"), weakref("target_b"), weakref("target_b")));
static int bare_first(void) __attribute__((weakref, alias("target_a"), weakref("target_b")));
static int weakref_first(void) __attribute__((weakref("target_a"), weakref("target_a"), alias("target_b")));
int run(void) { return alias_first() + bare_first() + weakref_first(); }
int later = missing;
