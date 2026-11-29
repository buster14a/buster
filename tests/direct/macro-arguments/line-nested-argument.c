#define PICK(a, b) a + b
#define ID(x) x
int value = PICK(ID(__LINE__),
0);
