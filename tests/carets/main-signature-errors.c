#if defined(FIRST)
int main(char a) { return a; }
#elif defined(SECOND)
int main(int a, int b) { return a + b; }
#elif defined(MANY)
int main(int a, int b, int c, int d) { return a + b + c + d; }
int main(int a, int b, int c, int d) { return a; }
#elif defined(RETURN)
long main(void) { return 0; }
#elif defined(EVERYTHING)
static const unsigned long main(char a, int b, int c, int d, int e) { return 0; }
#elif defined(VARIADIC)
int main(char a, ...) { return 0; }
#else
char *main(int a, char **b, int c) { return 0; }
#endif
