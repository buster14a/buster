#define PICK(a, b) a + b
#define LOCATION g(__LINE__)
int g(int);
int f(void) { return PICK(LOCATION,
0); }
