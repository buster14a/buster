#define REFERENCES __attribute__((weakref("target_a"), weakref("target_b")))
int function(void) REFERENCES;
extern int object REFERENCES;
[[gnu::weakref("target_a"), gnu::weakref("target_b")]] int standard(void);
int function(void) { return 7; }
int object = 11;
int later = missing;
