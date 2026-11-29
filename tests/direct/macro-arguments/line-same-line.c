#define PICK(a, b) a + b
#define LOCATION __LINE__
int value = PICK(__LINE__, LOCATION);
