#include <stdbool.h>
struct S { int i; bool b; };
bool ret(int a) { return a << 1; }
int init(int a) { bool x = a << 1; return x; }
void assign(struct S *s, int a) { s->b = a << 1; }
int take(bool);
int arg(int a) { return take(a << 1); }
struct S member(int a) { return (struct S){ .b = a << 1 }; }
int arm(int a, int c) { bool x = c ? a << 1 : 0; return x; }
