int size_only(int) __attribute__((alloc_size(1)));
int basic(int) __attribute__((alloc_align(1)));
int assumed(void) __attribute__((assume_aligned(8)));
[[gnu::alloc_align(1)]] int scoped(int);
int type_only(int) [[gnu::alloc_align(1)]];
extern const unsigned long int qualified(int) __attribute__((alloc_align(1)));
unsigned const int interleaved(int) __attribute__((alloc_align(1)));
unsigned _BitInt(9) indexed(int) __attribute__((alloc_align(1)));
_BitInt(4) small(int) __attribute__((alloc_align(1)));
_Atomic(int) atomic_result(int) __attribute__((alloc_align(1)));
__typeof__(1) queried(int) __attribute__((alloc_align(1)));
struct Tag { int field; } record_result(int) __attribute__((alloc_align(1)));
typedef int Return;
Return (grouped)(int) __attribute__((alloc_align(1)));
typedef int Function(int);
Function from_typedef __attribute__((alloc_align(1)));
Function assume_from_typedef __attribute__((assume_aligned(8)));
int (*function_pointer)(int) __attribute__((alloc_align(1)));
extern int earlier(int) __attribute__((alloc_align(1))), later(int) __attribute__((alloc_align(1)));

#define ALLOCATE(n) __attribute__((alloc_align(n)))
#define RESULT unsigned int
int macro_attribute(int) ALLOCATE(1);
RESULT macro_result(int) __attribute__((alloc_align(1)));
extern unsigned long multiline(int)
    __attribute__((alloc_align(1)));

void *valid_alloc(int) __attribute__((alloc_align(1)));
void *valid_assume(void) __attribute__((assume_aligned(8)));
