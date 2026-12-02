int direct(void) __attribute__((target("sse2,\x64en")));
int visibility __attribute__((visibility("hid\x64en")));
int clones(void) __attribute__((target_clones("default", "\400")));

#define TARGET(text) __attribute__((target(text)))
int expanded(void) TARGET("sse2,\x{100}");
int valid(void) TARGET("sse2");

_Static_assert(1, "prefix " "\o{400}");
_Static_assert(1, "\u{100000000}");
_Static_assert(1, "valid\t");
static const char evaluated[] = "\x64en";
static const char valid_evaluated[] = "\x64\377";
