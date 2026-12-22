int explicit_kr(a) int a; { return a + 2; }
int main(void) { return explicit_kr(40) != 42; }
