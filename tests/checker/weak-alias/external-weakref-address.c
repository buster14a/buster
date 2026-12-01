int f(void) __attribute__((weakref("target")));
int g(void) { return !!f; }
