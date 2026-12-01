static int target_a(void) { return 7; }
static int target_b(void) { return 11; }
#define PREFIX __attribute__((weakref, weakref))
PREFIX static int first(void) __attribute__((weakref("target_a"), weakref("target_b"))),
                  second(void) __attribute__((weakref("target_b"))), third(void), fourth(void);
static int third(void) { return 3; }
static int fourth(void) { return 5; }
int run(void) { return first() + second() + third() + fourth(); }
int later = missing;
