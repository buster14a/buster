int c[] = { [sizeof(void (*)(int, ...)) ... sizeof(void (*)(int, const char *, ...)) + 2] = 3 };
int d[sizeof(int (*)(int, ...)) + sizeof(int (*(*)(int, ...))(long, ...))] __attribute__((aligned(sizeof(int (*)(int, ...)))));
_Static_assert(sizeof c == 11 * sizeof(int) && sizeof d == 16 * sizeof(int) && __alignof__(d) == 8, "variadic type names in ranges and attributes");
