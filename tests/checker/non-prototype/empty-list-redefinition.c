// #4633: an empty-list definition after a K&R definition is a redefinition, not conflicting types; after its body it gets
// the definition's warning and the K&R definition the declaration form. So too after a merged prototype and for a library
// builtin's name; another result type still conflicts, and so does a (void) list.
int f(a) int a; { return a; }
int f() { int x = {{1}}; return 0; }
int g(int);
int g(a) int a; { return a; }
int g() { return 0; }
int abs(a) int a; { return a; }
int abs() { return 0; }
int h(a) int a; { return a; }
double h() { return 0; }
int k(a) int a; { return a; }
int k(void) { return 0; }
