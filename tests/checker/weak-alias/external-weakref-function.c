int f(int x) __attribute__((weakref("target")));
int f(int x) { return x; }
int g(void) { return f(0) + missing; }
