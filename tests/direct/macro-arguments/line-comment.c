#define PICK(a, b) a + b
int value = PICK(__LINE__, /* a comment
crossing the physical line */ 0);
