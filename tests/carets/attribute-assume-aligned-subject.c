#define ASSUME __attribute__((assume_aligned(8)))

int (*nonpointer_function)(void) ASSUME;
void *(*pointer_function)(void) __attribute__((assume_aligned(3)));
typedef int Function(void) ASSUME;
typedef void *PointerFunction(void) __attribute__((assume_aligned(3)));
Function *aliased_pointer ASSUME;
Function inherited_function ASSUME;
int genuine_function(void) __attribute__((assume_aligned("ignored")));
void *valid_function(void) ASSUME;

ASSUME int (*untaken_first)(void), real_second(void);
ASSUME int real_first(void), (*untaken_second)(void);

[[gnu::assume_aligned(8)]] int (*c23_pointer)(void);
[[gnu::assume_aligned(8)]] int c23_function(void);

void parameter(int (*pointer)(void) ASSUME);
struct Record { int (*pointer)(void) ASSUME; };
