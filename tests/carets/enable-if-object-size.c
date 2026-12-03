int maximum(char *p) __attribute__((enable_if(__builtin_object_size(p, 0) <= 8, "maximum size")));
int minimum(char *p) __attribute__((enable_if(__builtin_object_size(p, 1 + 1) <= 8, "minimum size")));
int known_small(void) { char a[4]; return maximum(a); }
int known_offset(void) { char a[16]; return maximum(a + 12); }
int unknown_minimum(char *p) { return minimum(p); }
#ifndef VALID_ONLY
int known_large(void) { char a[16]; return maximum(a); }
int unknown_maximum(char *p) { return maximum(p); }
#endif

int maximum(char *written);
int minimum(char *written);
int inherited_minimum(void) { char a[16]; return minimum(a); }
#ifndef VALID_ONLY
int inherited_maximum(void) { char a[4]; return maximum(a); }
int later = undeclared;
#endif
