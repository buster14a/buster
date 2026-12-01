int f(void) __attribute__((no_builtin("memcpy"), weakref("target")));
int g(void) __attribute__((weakref("target"), no_builtin("memcpy")));
int datum = missing;
