static int target_a(void) { return 7; }
static int target_b(void) { return 11; }
__attribute__((weakref)) static int single(void) __attribute__((weakref("target_a")));
__attribute__((weakref)) static int duplicate(void) __attribute__((weakref("target_a"), weakref("target_b")));
[[gnu::weakref]] static int standard(void) __attribute__((weakref("target_a"), weakref("target_b")));
__attribute__((weakref)) int external(void) __attribute__((weakref("target_a"), weakref("target_b")));
int external(void) { return 13; }
__attribute__((weakref)) static int plain(void);
static int plain(void) { return 17; }
int later = missing;
