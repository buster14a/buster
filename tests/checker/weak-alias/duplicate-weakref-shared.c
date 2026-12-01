static int target_a(void) { return 7; }
static int target_b(void) { return 11; }
static int internal(void);
__attribute__((weakref("target_a"), weakref("target_b"))) int first(void), internal(void), second(void);
int first(void) { return 3; }
int second(void) { return 5; }
int run(void) { return first() + internal() + second(); }
int later = missing;
