static int f(int);
extern int f(int x) __attribute__((weakref("target")));
int target(int x) { return x; }
int main(void) { return f(0); }
