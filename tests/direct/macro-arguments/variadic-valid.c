#define IGNORE(...) 17
int value = IGNORE() + IGNORE(1) + IGNORE(1, 2);
