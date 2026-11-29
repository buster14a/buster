#define PASTE(a, b) a ## b
int value = PASTE(__LINE__,
);
