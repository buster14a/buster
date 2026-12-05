int value(int);
struct S { int member; };
#define PLUS(x) ((x) + 1)
void literal(void) { return 7; }
void sum(int n) { return ((n + 3)); }
void call(int n) { return (int)value(n); }
void member(struct S s) { return s.member; }
void cond(int n) { return n ? n : (n + 1); }
void inc(int n) { return n++; }
void sub(int *p) { return p[2]; }
void cast(int n) { return (long)(n + 1); }
void macro(int n) { return PLUS(n); }
void multiline(int n) { return n +
                               2; }
void allowed(void) { return (void)0; }
int empty(void) { return; }
