static int target_a(void) { return 7; }
static int target_b(void) { return 11; }
static int repeated(void) __attribute__((weakref("target_a"), weakref("target_b")));
static int repeated(void) __attribute__((weakref("target_b")));
static int separate(void) __attribute__((weakref("target_a")));
static int separate(void) __attribute__((weakref("target_b")));
int later = missing;
