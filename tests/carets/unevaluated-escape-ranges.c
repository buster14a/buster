int f(void) __attribute__((target("sse2,\x73se4.2")));
int g(void) __attribute__((target_clones("default", "\163se4.2")));
_Static_assert(1, "A\0" "B\x41");

#define TARGET(x) __attribute__((target(x)))
int expanded(void) TARGET("sse2,\x73se4.2");
int valid(void) TARGET("sse2");
_Static_assert(1, "valid\t");
static const char evaluated[] = "\x41\012";
