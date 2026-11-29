#define IGNORE(a, b, ...) 17
int value = IGNORE(1, 2) + IGNORE(, ) + IGNORE(1, 2, 3);
