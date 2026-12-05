int maximum(char *p) __attribute__((enable_if(__builtin_object_size(p, 0) <= 8, "maximum size")));
int minimum(char *p) __attribute__((enable_if(__builtin_object_size(p, 1 + 1) <= 8, "minimum size")));
int closest(char *p) __attribute__((enable_if(__builtin_object_size((p), 1) <= 8, "closest object")));
int known_small(void) { char a[4]; return maximum(a); }
int known_offset(void) { char a[16]; return maximum(a + 12); }
int unknown_minimum(char *p) { return minimum(p); }
int known_subobject(void) { struct { char a[4], rest[16]; } s; return closest(&s.a[2]); }
int known_literal(void) { return closest("small"); }
char query_array[4];
__typeof__(maximum(query_array)) accepted_type_query;
#ifndef VALID_ONLY
int known_large(void) { char a[16]; return maximum(a); }
int unknown_maximum(char *p) { return maximum(p); }
int unknown_literal(void) { return maximum("small"); }
#endif

int maximum(char *written);
int minimum(char *written);
int inherited_minimum(void) { char a[16]; return minimum(a); }
#ifndef VALID_ONLY
int inherited_maximum(void) { char a[4]; return maximum(a); }
__typeof__(maximum(query_array)) inherited_type_query;
int later = undeclared;
#endif
